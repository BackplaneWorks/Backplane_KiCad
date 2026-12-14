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

#include <chrono>
#include <iostream>
#include <vector>

#include <wx/filename.h>

#include <advanced_config.h>
#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <core/profile.h>
#include <drc/drc_engine.h>
#include <mmh3_hash.h>
#include <pcb_io/pcb_io_mgr.h>
#include <settings/settings_manager.h>
#include <tool/tool_manager.h>
#include <zone.h>
#include <zone_filler.h>

#include <pcbnew_utils/board_test_utils.h>


/**
 * Headless zone-fill benchmark; times a full refill over N iterations.
 */
static int fill_bench_main_func( int argc, char** argv )
{
    if( argc < 2 )
    {
        std::cerr << "Usage: fill_bench <board.kicad_pcb> [iterations] [--untiled] [--compare-untiled]" << std::endl;
        return KI_TEST::RET_CODES::BAD_CMDLINE;
    }

    wxString boardPath = wxString::FromUTF8( argv[1] );
    int      iterations = argc > 2 ? std::atoi( argv[2] ) : 1;
    bool     untiled = false;
    bool     compareUntiled = false;

    for( int i = 3; i < argc; ++i )
    {
        if( std::string( argv[i] ) == "--untiled" )
            untiled = true;
        else if( std::string( argv[i] ) == "--compare-untiled" )
            compareUntiled = true;
    }

    // Fill each zone as a whole rather than tile by tile
    if( untiled )
        const_cast<ADVANCED_CFG&>( ADVANCED_CFG::GetCfg() ).m_ZoneFillTiled = false;

    std::unique_ptr<BOARD> board;

    {
        PROF_TIMER loadTimer;
        board = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP, boardPath, {}, nullptr, nullptr );
        std::cout << "Load: " << loadTimer.SinceStart<std::chrono::milliseconds>().count() << " ms"
                  << std::endl;
    }

    if( !board )
    {
        std::cerr << "Failed to load board" << std::endl;
        return KI_TEST::RET_CODES::TOOL_SPECIFIC;
    }

    BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();

    auto drcEngine = std::make_shared<DRC_ENGINE>( board.get(), &bds );
    drcEngine->InitEngine( wxFileName() );
    bds.m_DRCEngine = drcEngine;

    board->BuildListOfNets();
    board->BuildConnectivity();

    std::cout << "Zones: " << board->Zones().size() << ", nets: " << board->GetNetCount() << std::endl;

    TOOL_MANAGER toolMgr;
    toolMgr.SetEnvironment( board.get(), nullptr, nullptr, nullptr, nullptr );

    KI_TEST::DUMMY_TOOL* dummyTool = new KI_TEST::DUMMY_TOOL();
    toolMgr.RegisterTool( dummyTool );

    std::vector<ZONE*> toFill;

    for( ZONE* zone : board->Zones() )
        toFill.push_back( zone );

    for( int i = 0; i < iterations; ++i )
    {
        BOARD_COMMIT commit( dummyTool );
        ZONE_FILLER  filler( board.get(), &commit );

        PROF_TIMER fillTimer;
        bool       ok = filler.Fill( toFill, false, nullptr );
        double     ms = static_cast<double>( fillTimer.SinceStart<std::chrono::milliseconds>().count() );

        std::cout << "Fill #" << i << ": " << ms << " ms" << ( ok ? "" : " (FAILED)" )
                  << std::endl;
    }

    // Order-independent digest, so two configs can be checked for identical output.
    double             totalArea = 0.0;
    unsigned long long outlineCount = 0;
    unsigned long long vertexCount = 0;
    unsigned long long triangleCount = 0;
    unsigned long long untriangulated = 0;
    double             worstTriError = 0.0;
    unsigned long long strayTriangles = 0;

    // Order-sensitive so two runs match only when the fill is byte-identical, not merely
    // equal in area.
    MMH3_HASH streamHash( 0x5A4F4E45 );

    for( ZONE* zone : board->Zones() )
    {
        for( PCB_LAYER_ID layer : zone->GetLayerSet().Seq() )
        {
            if( !zone->HasFilledPolysForLayer( layer ) )
                continue;

            std::shared_ptr<SHAPE_POLY_SET> polys = zone->GetFilledPolysList( layer );
            totalArea += polys->Area();

            // The triangulation isn't part of the fill, but it has to cover it
            double triArea = 0.0;

            for( unsigned ii = 0; ii < polys->TriangulatedPolyCount(); ii++ )
            {
                const SHAPE_POLY_SET::TRIANGULATED_POLYGON* tri = polys->TriangulatedPolygon( ii );

                for( size_t jj = 0; jj < tri->GetTriangleCount(); jj++ )
                {
                    VECTOR2I a, b, c;
                    tri->GetTriangle( jj, a, b, c );

                    triArea += std::abs( (double) ( b.x - a.x ) * ( c.y - a.y )
                                         - (double) ( c.x - a.x ) * ( b.y - a.y ) ) / 2.0;
                }

                triangleCount += tri->GetTriangleCount();
            }

            // Nor may it cover anything else, which the area doesn't tell when triangles overlap
            {
                size_t total = 0;

                for( unsigned ii = 0; ii < polys->TriangulatedPolyCount(); ii++ )
                    total += polys->TriangulatedPolygon( ii )->GetTriangleCount();

                size_t step = std::max<size_t>( 1, total / 300 );
                size_t seen = 0;

                for( unsigned ii = 0; ii < polys->TriangulatedPolyCount(); ii++ )
                {
                    const SHAPE_POLY_SET::TRIANGULATED_POLYGON* tri = polys->TriangulatedPolygon( ii );

                    for( size_t jj = 0; jj < tri->GetTriangleCount(); jj++ )
                    {
                        if( seen++ % step != 0 )
                            continue;

                        VECTOR2I a, b, c;
                        tri->GetTriangle( jj, a, b, c );

                        double area = std::abs( (double) ( b.x - a.x ) * ( c.y - a.y )
                                                - (double) ( c.x - a.x ) * ( b.y - a.y ) ) / 2.0;

                        // Slivers have their centre on the outline as far as rounding goes
                        double longest = std::max( { ( b - a ).EuclideanNorm(), ( c - b ).EuclideanNorm(),
                                                     ( a - c ).EuclideanNorm() } );

                        if( longest == 0 || 2.0 * area / longest < 100 )
                            continue;

                        VECTOR2I centre( ( (int64_t) a.x + b.x + c.x ) / 3, ( (int64_t) a.y + b.y + c.y ) / 3 );
                        int      src = tri->GetSourceOutlineIndex();

                        if( !polys->Contains( centre, src, 0, false ) )
                            strayTriangles++;
                    }
                }
            }

            if( !polys->IsTriangulationUpToDate() )
                untriangulated++;
            else if( polys->Area() > 0 )
                worstTriError = std::max( worstTriError, std::abs( triArea - polys->Area() ) / polys->Area() );
            outlineCount += (unsigned long long) polys->OutlineCount();
            vertexCount += (unsigned long long) polys->FullPointCount();

            for( auto it = polys->CIterateWithHoles(); it; ++it )
            {
                streamHash.add( it->x );
                streamHash.add( it->y );
            }
        }
    }

    HASH_128 digest = streamHash.digest();

    // Fill once more with the whole-polygon code path and report how the copper differs
    if( compareUntiled && !untiled )
    {
        std::map<std::pair<ZONE*, PCB_LAYER_ID>, SHAPE_POLY_SET> tiled;

        for( ZONE* zone : board->Zones() )
        {
            for( PCB_LAYER_ID layer : zone->GetLayerSet().Seq() )
            {
                if( zone->HasFilledPolysForLayer( layer ) )
                    tiled[{ zone, layer }] = zone->GetFilledPolysList( layer )->CloneDropTriangulation();
            }
        }

        const_cast<ADVANCED_CFG&>( ADVANCED_CFG::GetCfg() ).m_ZoneFillTiled = false;

        {
            BOARD_COMMIT commit( dummyTool );
            ZONE_FILLER  filler( board.get(), &commit );
            PROF_TIMER   fillTimer;

            filler.Fill( toFill, false, nullptr );
            std::cout << "Untiled fill: " << fillTimer.SinceStart<std::chrono::milliseconds>().count()
                      << " ms" << std::endl;
        }

        const_cast<ADVANCED_CFG&>( ADVANCED_CFG::GetCfg() ).m_ZoneFillTiled = true;

        double refArea = 0.0;
        double onlyRef = 0.0;
        double onlyTiled = 0.0;
        double largestPiece = 0.0;
        double widestPiece = 0.0;
        int    layersCompared = 0;
        int    outlineMismatches = 0;
        int    missing = 0;

        for( ZONE* zone : board->Zones() )
        {
            for( PCB_LAYER_ID layer : zone->GetLayerSet().Seq() )
            {
                bool hasRef = zone->HasFilledPolysForLayer( layer );
                auto it = tiled.find( { zone, layer } );

                if( hasRef != ( it != tiled.end() ) )
                {
                    missing++;
                    continue;
                }

                if( !hasRef )
                    continue;

                SHAPE_POLY_SET ref = zone->GetFilledPolysList( layer )->CloneDropTriangulation();
                SHAPE_POLY_SET til = it->second;

                layersCompared++;
                refArea += ref.Area();

                if( ref.OutlineCount() != til.OutlineCount() )
                {
                    outlineMismatches++;
                    std::cout << "  outline count differs on " << zone->GetNetname() << " layer "
                              << layer << ": " << ref.OutlineCount() << " untiled, "
                              << til.OutlineCount() << " tiled" << std::endl;
                }

                ref.Unfracture();
                til.Unfracture();

                SHAPE_POLY_SET a = ref;
                a.BooleanSubtract( til );
                SHAPE_POLY_SET b = til;
                b.BooleanSubtract( ref );

                onlyRef += a.Area();
                onlyTiled += b.Area();

                for( SHAPE_POLY_SET* diff : { &a, &b } )
                {
                    for( int ii = 0; ii < diff->OutlineCount(); ++ii )
                    {
                        double area = diff->COutline( ii ).Area();
                        double perimeter = diff->COutline( ii ).Length();

                        largestPiece = std::max( largestPiece, area );

                        if( perimeter > 0 )
                            widestPiece = std::max( widestPiece, 2.0 * area / perimeter );
                    }
                }
            }
        }

        std::cout << std::scientific << "CompareSummary layers=" << layersCompared
                  << " missing=" << missing << " outline_mismatches=" << outlineMismatches
                  << " area_mm2=" << refArea / 1e12 << " only_untiled_mm2=" << onlyRef / 1e12
                  << " only_tiled_mm2=" << onlyTiled / 1e12 << " largest_piece_um2="
                  << largestPiece / 1e6 << " widest_piece_um=" << widestPiece / 1e3 << std::endl;
    }


    std::cout << "TriSummary triangles=" << triangleCount << " untriangulated=" << untriangulated
              << " stray_triangles=" << strayTriangles
              << " worst_area_error=" << std::scientific << worstTriError << std::endl;
    std::cout << "FillSummary area=" << std::fixed << totalArea << " outlines=" << outlineCount
              << " vertices=" << vertexCount << " streamhash=" << digest.ToString() << std::endl;

    return KI_TEST::RET_CODES::OK;
}


static bool registered = UTILITY_REGISTRY::Register( { "fill_bench",
                                                       "Benchmark zone filling on a board",
                                                       fill_bench_main_func } );
