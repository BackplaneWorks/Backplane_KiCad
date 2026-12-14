/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.TXT for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/old-licenses/gpl-2.0.html
 * or you may search the http://www.gnu.org website for the version 2 license,
 * or you may write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA
 */

#include <qa_utils/utility_registry.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iomanip>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include <wx/filename.h>

#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <drc/drc_engine.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_io/pcb_io_mgr.h>
#include <pcb_track.h>
#include <ratsnest/ratsnest_data.h>
#include <router/pns_item.h>
#include <router/pns_itemset.h>
#include <router/pns_kicad_iface.h>
#include <router/pns_placement_algo.h>
#include <router/pns_router.h>
#include <router/pns_routing_settings.h>
#include <router/pns_sizes_settings.h>
#include <tool/tool_manager.h>

#include <pcbnew_utils/board_test_utils.h>


namespace
{
using CLOCK = std::chrono::steady_clock;

/**
 * Timings of one benchmark stage, in microseconds.
 */
struct STAGE
{
    std::string         name;
    std::vector<double> samples;

    /// For the routing stages: how often the router did what was asked, which a time limit
    /// that gives up early would otherwise pass off as speed.
    int moveOk = -1;
    int reachedCursor = -1;
    int reachedTarget = -1;

    double Median() const
    {
        if( samples.empty() )
            return 0.0;

        std::vector<double> sorted = samples;
        std::sort( sorted.begin(), sorted.end() );
        return sorted[sorted.size() / 2];
    }

    double Worst() const
    {
        return samples.empty() ? 0.0 : *std::max_element( samples.begin(), samples.end() );
    }

    double Percentile( double aP ) const
    {
        if( samples.empty() )
            return 0.0;

        std::vector<double> sorted = samples;
        std::sort( sorted.begin(), sorted.end() );
        size_t idx = std::min( sorted.size() - 1, (size_t) std::floor( aP * sorted.size() ) );
        return sorted[idx];
    }
};


double timeUs( const std::function<void()>& aFunc )
{
    CLOCK::time_point start = CLOCK::now();
    aFunc();
    return std::chrono::duration<double, std::micro>( CLOCK::now() - start ).count();
}
} // namespace


/**
 * Headless benchmark of what an interactive session spends its time on, apart from drawing:
 * opening the board, building connectivity and the ratsnest, keeping them up to date while a
 * footprint moves, finding what is under the cursor, handing the board to the router and
 * routing a track with it.  Meant to be run before and after a change, on the same board.
 */
static int interact_bench_main_func( int argc, char** argv )
{
    if( argc < 2 )
    {
        std::cerr << "Usage: interact_bench <board.kicad_pcb> [iterations] [--json] "
                     "[--no-route] [--slow <ms>] [--job <n>]"
                  << std::endl;
        return KI_TEST::RET_CODES::BAD_CMDLINE;
    }

    wxString boardPath = wxString::FromUTF8( argv[1] );
    int      iterations = 5;
    bool     json = false;
    bool     route = true;
    double   slowMs = 0;
    long     onlyJob = -1;

    for( int i = 2; i < argc; ++i )
    {
        std::string arg( argv[i] );

        if( arg == "--json" )
            json = true;
        else if( arg == "--no-route" )
            route = false;
        else if( arg == "--slow" && i + 1 < argc )
            slowMs = std::atof( argv[++i] );
        else if( arg == "--job" && i + 1 < argc )
            onlyJob = std::atol( argv[++i] );
        else if( std::atoi( argv[i] ) > 0 )
            iterations = std::atoi( argv[i] );
    }

    std::vector<STAGE> stages;

    auto stage = [&]( const std::string& aName ) -> STAGE&
    {
        stages.push_back( { aName, {} } );
        return stages.back();
    };

    // Opening the board
    std::unique_ptr<BOARD> board;

    {
        STAGE& load = stage( "load" );

        for( int i = 0; i < std::max( 1, std::min( iterations, 3 ) ); ++i )
        {
            board.reset();

            load.samples.push_back( timeUs(
                    [&]()
                    {
                        board = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP, boardPath, {}, nullptr,
                                                  nullptr );
                    } ) );

            if( !board )
            {
                std::cerr << "Failed to load board" << std::endl;
                return KI_TEST::RET_CODES::TOOL_SPECIFIC;
            }
        }
    }

    BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();

    auto drcEngine = std::make_shared<DRC_ENGINE>( board.get(), &bds );
    drcEngine->InitEngine( wxFileName() );
    bds.m_DRCEngine = drcEngine;

    board->BuildListOfNets();

    // Connectivity and ratsnest from nothing
    {
        STAGE& build = stage( "connectivity_build" );

        for( int i = 0; i < iterations; ++i )
            build.samples.push_back( timeUs( [&]() { board->BuildConnectivity(); } ) );
    }

    std::shared_ptr<CONNECTIVITY_DATA> connectivity = board->GetConnectivity();

    // What every commit pays for the ratsnest when none of its nets changed
    {
        STAGE& rats = stage( "ratsnest_recalc_idle" );

        for( int i = 0; i < iterations; ++i )
            rats.samples.push_back( timeUs( [&]() { connectivity->RecalculateRatsnest(); } ) );
    }

    TOOL_MANAGER toolMgr;
    toolMgr.SetEnvironment( board.get(), nullptr, nullptr, nullptr, nullptr );

    KI_TEST::DUMMY_TOOL* dummyTool = new KI_TEST::DUMMY_TOOL();
    toolMgr.RegisterTool( dummyTool );

    // The footprint with most pads is the most expensive one to move
    FOOTPRINT* busiest = nullptr;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        if( !busiest || fp->Pads().size() > busiest->Pads().size() )
            busiest = fp;
    }

    if( busiest )
    {
        const VECTOR2I step( 250000, 150000 );

        // What each mouse move costs while the footprint is dragged
        STAGE& drag = stage( "drag_ratsnest" );

        std::vector<BOARD_ITEM*> items = { busiest };
        CONNECTIVITY_DATA        dynamic( connectivity, items, true );

        for( int i = 0; i < iterations * 20; ++i )
        {
            VECTOR2I offset = step * ( i + 1 );

            drag.samples.push_back( timeUs(
                    [&]()
                    {
                        connectivity->ComputeLocalRatsnest( items, &dynamic, offset );
                    } ) );
        }

        connectivity->HideLocalRatsnest();

        // And what dropping it costs, the undo of it too
        STAGE& push = stage( "move_commit" );
        STAGE& revert = stage( "move_revert" );

        for( int i = 0; i < iterations; ++i )
        {
            {
                BOARD_COMMIT commit( dummyTool );

                push.samples.push_back( timeUs(
                        [&]()
                        {
                            commit.Modify( busiest );
                            busiest->Move( step );
                            commit.Push( wxT( "bench move" ), SKIP_UNDO | SKIP_SET_DIRTY );
                        } ) );
            }

            {
                BOARD_COMMIT commit( dummyTool );
                commit.Modify( busiest );
                busiest->Move( step );

                revert.samples.push_back( timeUs( [&]() { commit.Revert(); } ) );
            }

            {
                BOARD_COMMIT commit( dummyTool );
                commit.Modify( busiest );
                busiest->Move( -step );
                commit.Push( wxT( "bench move back" ), SKIP_UNDO | SKIP_SET_DIRTY );
            }
        }
    }

    // What is under the cursor: every copper item asked at points all over the board
    {
        STAGE& hit = stage( "hit_test_point" );
        BOX2I  bbox = board->ComputeBoundingBox( false, true );
        const int grid = 12;
        const int accuracy = 50000;
        size_t    hits = 0;

        for( int iy = 0; iy < grid; ++iy )
        {
            for( int ix = 0; ix < grid; ++ix )
            {
                VECTOR2I pt( bbox.GetX() + (int64_t) bbox.GetWidth() * ( 2 * ix + 1 ) / ( 2 * grid ),
                             bbox.GetY() + (int64_t) bbox.GetHeight() * ( 2 * iy + 1 ) / ( 2 * grid ) );

                hit.samples.push_back( timeUs(
                        [&]()
                        {
                            for( PCB_TRACK* track : board->Tracks() )
                                hits += track->HitTest( pt, accuracy ) ? 1 : 0;

                            for( FOOTPRINT* fp : board->Footprints() )
                            {
                                if( !fp->HitTest( pt, accuracy ) )
                                    continue;

                                for( PAD* pad : fp->Pads() )
                                    hits += pad->HitTest( pt, accuracy ) ? 1 : 0;
                            }
                        } ) );
            }
        }

        if( !json )
            std::cout << "hit_test_point: " << hits << " hits" << std::endl;
    }

    // The router: taking the board in, then routing with it
    {
        PNS_KICAD_IFACE_BASE  iface;
        PNS::ROUTER           router;
        PNS::ROUTING_SETTINGS settings( nullptr, "" );
        PNS::SIZES_SETTINGS   sizes;

        iface.SetBoard( board.get() );
        router.SetInterface( &iface );
        router.LoadSettings( &settings );

        STAGE& sync = stage( "pns_sync_world" );

        for( int i = 0; i < iterations; ++i )
        {
            sync.samples.push_back( timeUs(
                    [&]()
                    {
                        router.ClearWorld();
                        router.SyncWorld();
                    } ) );
        }

        if( route )
        {
            sizes.SetTrackWidth( bds.GetCurrentTrackWidth() );
            sizes.SetViaDiameter( bds.GetCurrentViaSize() );
            sizes.SetViaDrill( bds.GetCurrentViaDrill() );
            router.UpdateSizes( sizes );
            router.SetMode( PNS::PNS_MODE_ROUTE_SINGLE );

            // One connection per net, pad to pad, on evenly spread nets; whether the net is
            // routed already makes no difference to the router
            std::vector<std::pair<PAD*, PAD*>> jobs;
            std::map<int, std::vector<PAD*>>   padsByNet;

            for( FOOTPRINT* fp : board->Footprints() )
            {
                for( PAD* pad : fp->Pads() )
                {
                    if( pad->GetNetCode() > 0 && pad->IsOnCopperLayer() )
                        padsByNet[pad->GetNetCode()].push_back( pad );
                }
            }

            for( auto& [net, pads] : padsByNet )
            {
                if( pads.size() >= 2 && pads[0]->GetPosition() != pads[1]->GetPosition() )
                    jobs.emplace_back( pads[0], pads[1] );
            }

            const size_t wanted = 24;
            const size_t stride = std::max<size_t>( 1, jobs.size() / wanted );
            const int    moves = 16;

            for( PNS::PNS_MODE mode : { PNS::RM_Walkaround, PNS::RM_Shove } )
            {
                STAGE& move = stage( mode == PNS::RM_Shove ? "pns_move_shove"
                                                             : "pns_move_walkaround" );
                int started = 0;

                move.moveOk = 0;
                move.reachedCursor = 0;
                move.reachedTarget = 0;

                router.Settings().SetMode( mode );

                for( size_t j = 0; j < jobs.size(); j += stride )
                {
                    // One connection alone, as --slow named it, for a profiler
                    if( onlyJob >= 0 && (long) j != onlyJob )
                        continue;

                    VECTOR2I from = jobs[j].first->GetPosition();
                    VECTOR2I to = jobs[j].second->GetPosition();

                    PNS::ITEM*    startItem = nullptr;
                    PNS::ITEM_SET hovered = router.QueryHoverItems( from );

                    for( PNS::ITEM* candidate : hovered.Items() )
                    {
                        if( candidate->Parent() == jobs[j].first )
                        {
                            startItem = candidate;
                            break;
                        }
                    }

                    if( !startItem )
                        continue;

                    if( !router.StartRouting( from, startItem, startItem->Layers().Start() ) )
                        continue;

                    started++;

                    for( int m = 1; m <= moves; ++m )
                    {
                        VECTOR2I cursor( from.x + (int64_t) ( to.x - from.x ) * m / moves,
                                         from.y + (int64_t) ( to.y - from.y ) * m / moves );
                        bool     ok = false;

                        move.samples.push_back(
                                timeUs( [&]() { ok = router.Move( cursor, nullptr ); } ) );

                        // Name the moves worth a profiler's time
                        if( slowMs > 0 && move.samples.back() > slowMs * 1000.0 )
                        {
                            std::cerr << "slow " << move.name << ": "
                                      << move.samples.back() / 1000.0 << " ms, net "
                                      << jobs[j].first->GetNetname().ToStdString() << ", "
                                      << jobs[j].first->GetParentFootprint()->GetReference().ToStdString()
                                      << "." << jobs[j].first->GetNumber().ToStdString() << " -> "
                                      << jobs[j].second->GetParentFootprint()->GetReference().ToStdString()
                                      << "." << jobs[j].second->GetNumber().ToStdString()
                                      << ", step " << m << "/" << moves << ", job " << j
                                      << std::endl;
                        }

                        bool atCursor = router.Placer()
                                        && router.Placer()->CurrentEnd() == cursor;

                        move.moveOk += ok ? 1 : 0;
                        move.reachedCursor += atCursor ? 1 : 0;

                        if( m == moves && atCursor )
                            move.reachedTarget++;
                    }

                    router.StopRouting();
                }

                if( !json )
                    std::cout << move.name << ": " << started << " connections, "
                              << move.moveOk << "/" << move.samples.size() << " moves ok, "
                              << move.reachedCursor << " at the cursor, " << move.reachedTarget
                              << " reached the far pad" << std::endl;
            }
        }

        router.ClearWorld();
    }

    if( json )
    {
        std::cout << "{\"board\":\"" << wxFileName( boardPath ).GetFullName().ToStdString()
                  << "\",\"tracks\":" << board->Tracks().size() << ",\"footprints\":"
                  << board->Footprints().size() << ",\"nets\":" << board->GetNetCount()
                  << ",\"stages\":{";

        for( size_t i = 0; i < stages.size(); ++i )
        {
            const STAGE& s = stages[i];

            std::cout << ( i ? "," : "" ) << "\"" << s.name << "\":{\"n\":" << s.samples.size()
                      << std::fixed << std::setprecision( 1 ) << ",\"median_us\":" << s.Median()
                      << ",\"p95_us\":" << s.Percentile( 0.95 ) << ",\"max_us\":" << s.Worst();

            if( s.moveOk >= 0 )
            {
                std::cout << ",\"move_ok\":" << s.moveOk << ",\"at_cursor\":" << s.reachedCursor
                          << ",\"reached_target\":" << s.reachedTarget;
            }

            std::cout << "}";
        }

        std::cout << "}}" << std::endl;
    }
    else
    {
        std::cout << "Board: " << board->Tracks().size() << " tracks, "
                  << board->Footprints().size() << " footprints, " << board->GetNetCount()
                  << " nets" << std::endl;
        std::cout << std::left << std::setw( 22 ) << "stage" << std::right << std::setw( 6 ) << "n"
                  << std::setw( 14 ) << "median ms" << std::setw( 14 ) << "p95 ms"
                  << std::setw( 14 ) << "max ms" << std::endl;

        for( const STAGE& s : stages )
        {
            std::cout << std::left << std::setw( 22 ) << s.name << std::right << std::setw( 6 )
                      << s.samples.size() << std::fixed << std::setprecision( 3 )
                      << std::setw( 14 ) << s.Median() / 1000.0 << std::setw( 14 )
                      << s.Percentile( 0.95 ) / 1000.0 << std::setw( 14 ) << s.Worst() / 1000.0
                      << std::endl;
        }
    }

    return KI_TEST::RET_CODES::OK;
}


static bool registered = UTILITY_REGISTRY::Register( { "interact_bench",
                                                       "Benchmark interactive editing paths "
                                                       "on a board",
                                                       interact_bench_main_func } );
