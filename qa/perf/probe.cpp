// SPDX-License-Identifier: GPL-3.0-or-later
// Only linked into the stand-alone QA benchmark executables.
#include <boost/test/unit_test.hpp>
#include <algorithm>
#include "timing.h"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <mutex>
#include <wx/filename.h>
#include <wx/scopeguard.h>
#include <pgm_base.h>
#include <project.h>
#include <settings/settings_manager.h>
#include <libraries/library_manager.h>
#include <libraries/library_table.h>

#ifdef PCBNEW
#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <footprint.h>
#include <project_pcb.h>
#include <richio.h>
#include <netlist_reader/pcb_netlist.h>
#include <netlist_reader/netlist_reader.h>
#include <footprint_library_adapter.h>
#include <length_delay_calculation/length_delay_calculation.h>
#include <pad.h>
#include <pcb_io/pcb_io_mgr.h>
#include <pcb_track.h>
#include <pcbnew_utils/board_test_utils.h>
#include <qa_utils/wx_utils/wx_assert.h>
#include <ratsnest/ratsnest_data.h>
#include <router/pns_itemset.h>
#include <router/pns_kicad_iface.h>
#include <router/pns_line.h>
#include <router/pns_node.h>
#include <router/pns_placement_algo.h>
#include <router/pns_router.h>
#include <router/pns_routing_settings.h>
#include <router/pns_sizes_settings.h>
#include <tool/tool_manager.h>
#include <zone.h>
#include <zone_filler.h>
#else
#include <lib_symbol.h>
#include <schematic.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_io/kicad_sexpr/sch_io_kicad_sexpr.h>
#include <libraries/symbol_library_adapter.h>
#endif

namespace
{
void libraries( bool aSearch, std::ostream& aOut )
{
#ifdef PCBNEW
    using ADAPTER = FOOTPRINT_LIBRARY_ADAPTER;
    constexpr auto type = LIBRARY_TABLE_TYPE::FOOTPRINT;
#else
    using ADAPTER = SYMBOL_LIBRARY_ADAPTER;
    constexpr auto type = LIBRARY_TABLE_TYPE::SYMBOL;
#endif
    PROJECT project;
    LIBRARY_MANAGER manager( &project );
    manager.RegisterAdapter( type, std::make_unique<ADAPTER>( manager ) );
    auto& adapter = *static_cast<ADAPTER*>( manager.Adapter( type ).value() );
    std::vector<wxString> libs;
    std::vector<wxString> hits;
    size_t names = 0;
    measure( [&]()
    {
        manager.LoadGlobalTables( { type } );
        for( auto* row : manager.Rows( type ) )
            libs.push_back( row->Nickname() );

        if( aSearch )
        {
            adapter.AsyncLoad();
            adapter.BlockUntilLoaded();

            for( const wxString& lib : libs )
            {
#ifdef PCBNEW
                auto entries = adapter.GetFootprintNames( lib );
#else
                auto entries = adapter.GetSymbolNames( lib );
#endif
                names += entries.size();

                for( const wxString& name : entries )
                {
                    if( name.Lower().Contains( "usb" ) )
                        hits.push_back( lib + ":" + name );
                }
            }
        }
    } );

    BOOST_REQUIRE( !libs.empty() );
    BOOST_REQUIRE( !aSearch || !hits.empty() );
    std::sort( libs.begin(), libs.end() );
    std::sort( hits.begin(), hits.end() );
    aOut << libs.size() << ' ' << names << ' ' << hits.size() << '\n';

    for( const auto& lib : libs )
        aOut << lib.ToStdString() << '\n';

    for( const auto& hit : hits )
        aOut << hit.ToStdString() << '\n';

    // An untimed replay asks for real objects, including entries that
    // do not match the timed search. Compare fresh and indexed processes.
    if( aSearch && std::getenv( "KPERF_LIBRARY_OBJECTS" ) )
    {
        auto field = [&]( const wxString& value )
        {
            std::string bytes = value.ToStdString( wxConvUTF8 );
            aOut << bytes.size() << ':' << bytes;
        };

        for( const auto& lib : libs )
        {
            field( lib );
#ifdef PCBNEW
            auto entries = adapter.GetFootprintNames( lib );

            for( const wxString& name : entries )
            {
                std::unique_ptr<FOOTPRINT> fp( adapter.LoadFootprint( lib, name, true ) );
                BOOST_REQUIRE( fp && fp->GetFPID().GetLibItemName().wx_str() == name );
                field( name );
                field( fp->GetLibDescription() );
                field( fp->GetKeywords() );
                aOut << ' ' << fp->GetPadCount() << ' ' << fp->GraphicalItems().size() << '\n';
            }

            auto all = adapter.GetFootprints( lib );
            BOOST_REQUIRE_EQUAL( entries.size(), all.size() );

            for( auto* fp : all )
                field( fp->GetFPID().GetLibItemName().wx_str() );
#else
            auto entries = adapter.GetSymbolNames( lib );

            for( const wxString& name : entries )
            {
                LIB_SYMBOL* symbol = adapter.LoadSymbol( lib, name );
                BOOST_REQUIRE( symbol && symbol->GetName() == name );
                field( name );
                field( symbol->GetDescription() );
                field( symbol->GetKeyWords() );

                for( const auto& filter : symbol->GetFPFilters() )
                    field( filter );

                aOut << ' ' << symbol->IsDerived() << ' ' << symbol->GetUnitCount() << ' '
                     << symbol->GetPinCount() << ' ' << symbol->IsPower() << ' '
                     << symbol->GetExcludedFromBOM() << ' ' << symbol->GetExcludedFromBoard() << '\n';
            }

            auto all = adapter.GetSymbols( lib );
            BOOST_REQUIRE_EQUAL( entries.size(), all.size() );

            for( auto* symbol : all )
                field( symbol->GetName() );
#endif
        }
    }

    BOOST_REQUIRE( adapter.GetLibraryLoadErrors().empty() );
}

#ifdef PCBNEW
void connectivity( BOARD& aBoard, std::ostream& aOut )
{
    auto graph = aBoard.GetConnectivity();
    aOut << graph->GetNetCount() << ' ' << graph->GetNodeCount() << ' '
         << graph->GetPadCount() << ' ' << graph->GetUnconnectedCount( false ) << '\n';
    std::vector<std::string> edges;
    graph->RunOnUnconnectedEdges( [&]( CN_EDGE& edge )
    {
        auto endpoint = []( auto node )
        {
            return node->Parent()->m_Uuid.AsString().ToStdString() + " "
                    + std::to_string( node->Pos().x ) + " " + std::to_string( node->Pos().y );
        };
        auto a = endpoint( edge.GetSourceNode() );
        auto b = endpoint( edge.GetTargetNode() );
        edges.push_back( std::min( a, b ) + " " + std::max( a, b ) );
        return true;
    } );
    std::sort( edges.begin(), edges.end() );

    for( const auto& edge : edges )
        aOut << edge << '\n';

    for( auto* fp : aBoard.Footprints() )
    {
        for( auto* pad : fp->Pads() )
            aOut << pad->m_Uuid.AsString().ToStdString() << ' ' << pad->GetNetCode() << '\n';
    }

    for( auto* track : aBoard.Tracks() )
        aOut << track->m_Uuid.AsString().ToStdString() << ' ' << track->GetNetCode() << '\n';
}

void fill( BOARD& aBoard, std::ostream& aOut )
{
    TOOL_MANAGER tools;
    tools.SetEnvironment( &aBoard, nullptr, nullptr, nullptr, nullptr );
    auto* dummy = new KI_TEST::DUMMY_TOOL();
    tools.RegisterTool( dummy );
    BOARD_COMMIT commit( dummy );
    ZONE_FILLER filler( &aBoard, &commit );
    std::vector<ZONE*> zones( aBoard.Zones().begin(), aBoard.Zones().end() );
    BOOST_REQUIRE( !zones.empty() );
    bool ok = false;
    measure( [&]() { ok = filler.Fill( zones, false, nullptr ); } );
    BOOST_REQUIRE( ok );

    aOut << std::setprecision( 17 );
    size_t vertices = 0;

    for( auto* zone : zones )
    {
        for( auto layer : zone->GetLayerSet().Seq() )
        {
            if( !zone->HasFilledPolysForLayer( layer ) )
                continue;

            auto polys = zone->GetFilledPolysList( layer );
            aOut << "zone " << zone->m_Uuid.AsString().ToStdString() << ' ' << int( layer ) << ' '
                 << polys->Area() << ' ' << polys->OutlineCount() << ' ' << polys->FullPointCount() << '\n';
            vertices += polys->FullPointCount();

            for( int i = 0; i < polys->OutlineCount(); ++i )
            {
                for( int h = -1; h < polys->HoleCount( i ); ++h )
                {
                    const auto& chain = h < 0 ? polys->COutline( i ) : polys->CHole( i, h );
                    aOut << i << ' ' << h << ' ' << chain.PointCount();

                    for( int j = 0; j < chain.PointCount(); ++j )
                        aOut << ' ' << chain.CPoint( j ).x << ' ' << chain.CPoint( j ).y;

                    aOut << '\n';
                }
            }
        }
    }

    size_t copperZones = std::count_if( zones.begin(), zones.end(),
                                        []( ZONE* z ) { return !z->GetIsRuleArea(); } );
    aOut << "total " << zones.size() << ' ' << copperZones << ' ' << vertices << '\n';

    if( copperZones )
        BOOST_REQUIRE_GT( vertices, 0u );
    else
        BOOST_REQUIRE_EQUAL( vertices, 0u );
}

// The same pad-to-pad workload as qa_pcbnew_tools interact_bench. Each Move
// is measured separately. Keep the route outcome and trace after each event.
void route( BOARD& aBoard, bool aShove, std::ostream& aOut )
{
    auto& bds = aBoard.GetDesignSettings();
    PNS_KICAD_IFACE_BASE iface;
    PNS::ROUTER router;
    PNS::ROUTING_SETTINGS settings( nullptr, "" );
    PNS::SIZES_SETTINGS sizes;
    iface.SetBoard( &aBoard );
    router.SetInterface( &iface );
    router.LoadSettings( &settings );
    router.SyncWorld();
    sizes.SetTrackWidth( bds.GetCurrentTrackWidth() );
    sizes.SetViaDiameter( bds.GetCurrentViaSize() );
    sizes.SetViaDrill( bds.GetCurrentViaDrill() );
    router.UpdateSizes( sizes );
    router.SetMode( PNS::PNS_MODE_ROUTE_SINGLE );
    router.Settings().SetMode( aShove ? PNS::RM_Shove : PNS::RM_Walkaround );
    std::map<int, std::vector<PAD*>> nets;
    std::vector<std::pair<PAD*, PAD*>> jobs;

    for( auto* fp : aBoard.Footprints() )
    {
        for( auto* pad : fp->Pads() )
        {
            if( pad->GetNetCode() > 0 && pad->IsOnCopperLayer() )
                nets[pad->GetNetCode()].push_back( pad );
        }
    }

    for( auto& [net, pads] : nets )
    {
        if( pads.size() >= 2 && pads[0]->GetPosition() != pads[1]->GetPosition() )
            jobs.emplace_back( pads[0], pads[1] );
    }

    size_t stride = std::max<size_t>( 1, jobs.size() / 24 );
    int moves = 0;
    const bool validate = std::getenv( "KPERF_VALIDATE_PNS" ) != nullptr;

    if( validate )
    {
        for( auto constraint : { CLEARANCE_CONSTRAINT, HOLE_CLEARANCE_CONSTRAINT,
                                HOLE_TO_HOLE_CONSTRAINT, EDGE_CLEARANCE_CONSTRAINT,
                                PHYSICAL_CLEARANCE_CONSTRAINT, PHYSICAL_HOLE_CLEARANCE_CONSTRAINT } )
        {
            std::cerr << "KPERF_RULE " << int( constraint ) << ' '
                      << bds.m_DRCEngine->HasGeometryDependentRules( constraint ) << '\n';
        }
    }

    // In the supplied release, optimizeTailHeadTransition can call Slice on
    // an empty head. Keep the wxCHECK failure and its normal return value.
    // Fail the test after collecting the rest of the trace, not mid-move.
    static thread_local int failures;
    failures = 0;
    auto original = wxSetAssertHandler(
            []( const wxString& file, int line, const wxString& func,
                const wxString& cond, const wxString& msg )
            {
                if( !file.EndsWith( "shape_line_chain.cpp" ) || func != "Slice"
                    || ( cond != "aEndIndex >= 0" && cond != "\"aEndIndex >= 0\"" ) || !wxThread::IsMain() )
                {
                    KI_TEST::wxAssertThrower( file, line, func, cond, msg );
                }

                ++failures;
                std::cerr << "KPERF_ASSERT " << file.ToStdString() << ':' << line << ' '
                          << func.ToStdString() << ' ' << cond.ToStdString() << std::endl;
            } );

    for( size_t j = 0; j < jobs.size(); j += stride )
    {
        auto [first, last] = jobs[j];
        VECTOR2I from = first->GetPosition();
        VECTOR2I to = last->GetPosition();
        PNS::ITEM* start = nullptr;
        auto hovered = router.QueryHoverItems( from );

        for( auto* item : hovered.Items() )
        {
            if( item->Parent() == first )
            {
                start = item;
                break;
            }
        }

        aOut << "job " << j << ' ' << first->m_Uuid.AsString().ToStdString() << ' '
             << last->m_Uuid.AsString().ToStdString() << '\n';

        if( !start || !router.StartRouting( from, start, start->Layers().Start() ) )
        {
            aOut << "start failed\n";
            continue;
        }

        for( int m = 1; m <= 16; ++m )
        {
            VECTOR2I cursor( from.x + int64_t( to.x - from.x ) * m / 16,
                             from.y + int64_t( to.y - from.y ) * m / 16 );
            bool ok = false;
            measure( [&]() { ok = router.Move( cursor, nullptr ); } );
            ++moves;
            aOut << m << ' ' << ok << " failures " << failures;

            if( auto* placer = router.Placer() )
            {
                VECTOR2I end = placer->CurrentEnd();
                aOut << ' ' << ( end == cursor ) << ' ' << end.x << ' ' << end.y;
                auto traces = placer->Traces();

                for( auto* item : traces.Items() )
                {
                    if( item->OfKind( PNS::ITEM::LINE_T ) )
                    {
                        auto* line = static_cast<PNS::LINE*>( item );
                        // Extra probes can populate routing caches. Run them only in an
                        // independent untimed replay on the current branch of the world.
                        if( validate )
                        {
                            auto* node = placer->CurrentNode();
                            BOOST_REQUIRE( node );
                            auto obstacle = node->CheckColliding( line );
                            std::cerr << "KPERF_VALID " << moves << ' ' << line->SegmentCount()
                                      << ' ' << obstacle.has_value() << ' '
                                      << ( obstacle && obstacle->m_item->OfKind( PNS::ITEM::SOLID_T ) )
                                      << ' ' << ( end == cursor ) << '\n';
                        }

                        aOut << " line " << line->Width() << ' ' << line->PointCount();

                        for( int i = 0; i < line->PointCount(); ++i )
                            aOut << ' ' << line->CPoint( i ).x << ' ' << line->CPoint( i ).y;
                    }
                }
            }

            aOut << '\n';
        }

        router.StopRouting();
    }

    wxSetAssertHandler( original );
    router.ClearWorld();
    BOOST_REQUIRE_GT( moves, 0 );
    std::cout << "KPERF_ROUTE_END " << moves << ' ' << failures << std::endl;
    BOOST_CHECK_EQUAL( failures, 0 );
}

void drc( BOARD& aBoard, DRC_ENGINE& aEngine, std::ostream& aOut )
{
    NETLIST netlist;
    KICAD_NETLIST_READER reader( new FILE_LINE_READER( std::getenv( "KPERF_NETLIST" ) ), &netlist );
    reader.LoadNetlist();
    BOOST_REQUIRE_GT( netlist.GetCount(), 0u );
    aEngine.SetSchematicNetlist( &netlist );
    auto* adapter = PROJECT_PCB::FootprintLibAdapter( aBoard.GetProject() );
    auto& manager = Pgm().GetLibraryManager();
    manager.LoadGlobalTables( { LIBRARY_TABLE_TYPE::FOOTPRINT } );
    manager.LoadProjectTables( aBoard.GetProject()->GetProjectDirectory(), { LIBRARY_TABLE_TYPE::FOOTPRINT } );
    std::set<wxString> used;

    for( auto* fp : aBoard.Footprints() )
    {
        wxString nickname = fp->GetFPID().GetLibNickname().wx_str();

        if( !nickname.IsEmpty() )
            used.insert( nickname );
    }

    adapter->AsyncLoad( used );
    adapter->BlockUntilLoaded();
    std::mutex mutex;
    std::vector<std::tuple<std::shared_ptr<DRC_ITEM>, VECTOR2I, int>> errors;
    aEngine.SetViolationHandler(
            [&]( const std::shared_ptr<DRC_ITEM>& item, const VECTOR2I& pos, int layer,
                 const std::function<void( PCB_MARKER* )>& )
            {
                std::lock_guard lock( mutex );
                errors.emplace_back( item, pos, layer );
            } );
    measure( [&]() { aEngine.RunTests( EDA_UNITS::MM, true, true ); } );
    aEngine.SetSchematicNetlist( nullptr );
    aEngine.SetViolationHandler( {} );
    std::vector<std::string> rows;

    for( const auto& [item, pos, layer] : errors )
    {
        std::ostringstream row;
        row << item->GetErrorCode() << ' ' << pos.x << ' ' << pos.y << ' ' << layer << ' '
            << item->GetErrorMessage( false ).ToStdString();

        for( auto id : item->GetIDs() )
            row << ' ' << id.AsString().ToStdString();

        rows.push_back( row.str() );
    }

    std::sort( rows.begin(), rows.end() );
    aOut << rows.size() << '\n';

    for( const auto& row : rows )
        aOut << row << '\n';
}
#endif
}

BOOST_AUTO_TEST_CASE( PerfStage )
{
    const std::string stage = std::getenv( "KPERF_STAGE" );
    std::ofstream out( std::getenv( "KPERF_OUTPUT" ) );
    out.exceptions( std::ios::badbit | std::ios::failbit );

    if( stage.ends_with( "_table" ) || stage.ends_with( "_search" ) )
    {
        // Aggregate short table loads only in the untimed source profile.
        int repeat = stage.ends_with( "_table" ) && std::getenv( "KPERF_PCS" ) ? 128 : 1;

        for( int i = 0; i < repeat; ++i )
            libraries( stage.ends_with( "_search" ), out );

        out.close();
        return;
    }

    wxString path = wxString::FromUTF8( std::getenv( "KPERF_INPUT" ) );
    wxFileName project( path );
    project.SetExt( "kicad_pro" );
    auto& settings = Pgm().GetSettingsManager();
    BOOST_REQUIRE( settings.LoadProject( project.GetFullPath() ) );
    wxON_BLOCK_EXIT_OBJ2( settings, SETTINGS_MANAGER::UnloadProject, &settings.Prj(), false );

#ifdef PCBNEW
    std::unique_ptr<BOARD> board;
    auto load = [&]() { board = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP, path, {}, nullptr, nullptr ); };

    if( stage == "pcb_load" )
    {
        measure( load );
        BOOST_REQUIRE( board );
        out << board->Footprints().size() << ' ' << board->Tracks().size() << ' '
            << board->Zones().size() << ' ' << board->GetNetCount() << '\n';
        return;
    }

    load();
    BOOST_REQUIRE( board );
    board->SetProject( &settings.Prj() );
    board->BuildListOfNets();
    auto& bds = board->GetDesignSettings();
    auto engine = std::make_shared<DRC_ENGINE>( board.get(), &bds );
    bds.m_DRCEngine = engine;
    engine->InitEngine( wxFileName( board->GetDesignRulesPath() ) );
    bool built = false;
    auto build = [&]() { built = board->BuildConnectivity(); };

    if( stage == "connectivity" )
        measure( build );
    else
        build();

    BOOST_REQUIRE( built );
    board->GetLengthCalculation()->SynchronizeTuningProfileProperties();
    std::unordered_set<wxString> classes;
    board->SynchronizeComponentClasses( classes );

    if( stage == "ratsnest" )
    {
        auto graph = board->GetConnectivity();

        for( auto* fp : board->Footprints() )
            graph->MarkItemNetAsDirty( fp );

        for( auto* track : board->Tracks() )
            graph->MarkItemNetAsDirty( track );

        for( auto* zone : board->Zones() )
            graph->MarkItemNetAsDirty( zone );

        measure( [&]() { graph->RecalculateRatsnest(); } );
    }

    if( stage == "connectivity" || stage == "ratsnest" )
        connectivity( *board, out );
    else if( stage == "fill" )
        fill( *board, out );
    else if( stage == "drc_engine" )
        drc( *board, *engine, out );
    else if( stage == "shove" || stage == "walkaround" )
        route( *board, stage == "shove", out );
    else
        BOOST_FAIL( stage );
#else
    BOOST_REQUIRE_EQUAL( stage, "sch_load" );
    SCHEMATIC schematic( &settings.Prj() );
    schematic.Reset();
    SCH_SHEET* initial = schematic.GetTopLevelSheet( 0 );
    SCH_IO_KICAD_SEXPR reader;
    SCH_SHEET* root = nullptr;
    measure( [&]() { root = reader.LoadSchematicFile( path, &schematic ); } );
    BOOST_REQUIRE( root );
    schematic.AddTopLevelSheet( root );
    schematic.RemoveTopLevelSheet( initial );
    delete initial;
    BOOST_REQUIRE_MESSAGE( reader.GetError().IsEmpty(), reader.GetError().ToStdString() );
    SCH_SCREENS screens( schematic.Root() );
    out << screens.GetCount() << '\n';

    for( auto* s = screens.GetFirst(); s; s = screens.GetNext() )
        out << wxFileName( s->GetFileName() ).GetFullName().ToStdString() << ' ' << s->Items().size() << '\n';
#endif
    out.close();
}
