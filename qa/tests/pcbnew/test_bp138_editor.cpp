/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <board.h>
#include <hdi_layer_sets.h>
#include <tools/pcb_midpoint.h>
#include <project/board_project_settings_params.h>
#include <settings/json_settings.h>
#include <zone_fill_grid.h>


BOOST_AUTO_TEST_SUITE( EditorGeometry )


BOOST_AUTO_TEST_CASE( TileOriginsAcrossZero )
{
    // Both offsets are 3 billion IU.  The final tile overhangs the positive
    // coordinate limit, but its origin and the previous tile's end coincide.
    const BOX2I bounds( VECTOR2I( -1500000000, -1500000000 ),
                        BOX2I::SizeVec( 3600000000LL, 3600000000LL ) );
    const BOX2I last = ZONE_FILL_GRID::Core( bounds, 4, 1000000000, 15 );
    const BOX2I prev = ZONE_FILL_GRID::Core( bounds, 4, 1000000000, 10 );

    BOOST_CHECK_EQUAL( last.GetOrigin(), VECTOR2I( 1500000000, 1500000000 ) );
    BOOST_CHECK_EQUAL( prev.GetEnd(), last.GetOrigin() );
    BOOST_CHECK_EQUAL( last.GetRight(), std::numeric_limits<int>::max() );
    BOOST_CHECK_EQUAL( last.GetBottom(), std::numeric_limits<int>::max() );
    BOOST_CHECK( last.Contains( bounds.GetEnd() ) );
}


BOOST_AUTO_TEST_CASE( LayerSetOrderAndVisibilityRoundTrip )
{
    JSON_SETTINGS settings( "layers", SETTINGS_LOC::NONE, 0 );
    std::vector<LAYER_PRESET> sets;
    PARAM_LAYER_PRESET param( "board.layer_presets", &sets );

    sets.emplace_back( wxS( "Z bottom" ), LSET{ B_Cu, B_SilkS }, true );
    sets.back().activeLayer = B_Cu;
    sets.emplace_back( wxS( "A buried" ), LSET{ In1_Cu, In2_Cu }, false );
    sets.back().activeLayer = In2_Cu;
    sets.back().renderLayers.reset();

    param.Store( &settings );
    sets.clear();
    param.Load( settings );

    BOOST_REQUIRE_EQUAL( sets.size(), 2u );
    BOOST_CHECK_EQUAL( sets[0].name, wxS( "Z bottom" ) );
    BOOST_CHECK_EQUAL( sets[0].activeLayer, B_Cu );
    BOOST_CHECK( sets[0].flipBoard );
    BOOST_CHECK( ( sets[0].layers == LSET{ B_Cu, B_SilkS } ) );
    BOOST_CHECK_EQUAL( sets[1].name, wxS( "A buried" ) );
    BOOST_CHECK_EQUAL( sets[1].activeLayer, In2_Cu );
    BOOST_CHECK( !sets[1].flipBoard );
    BOOST_CHECK( ( sets[1].layers == LSET{ In1_Cu, In2_Cu } ) );
    BOOST_CHECK( sets[1].renderLayers.none() );
}


BOOST_AUTO_TEST_CASE( CenterBetweenAxesAndOddCoordinates )
{
    using namespace PCB_MIDPOINT;
    const VECTOR2I first( 1700000000, -1200000001 );
    const VECTOR2I second( 1500000001, -1400000000 );
    const VECTOR2I target( 1600000000, -1300000000 );
    const VECTOR2I current( 1600000017, -1300000023 );

    BOOST_CHECK_EQUAL( Center( first, second ), target );
    BOOST_CHECK_EQUAL( Center( second, first ), target );
    BOOST_CHECK_EQUAL( Delta( current, first, second, AXIS::XY ), VECTOR2I( -17, 23 ) );
    BOOST_CHECK_EQUAL( Delta( current, first, second, AXIS::X ), VECTOR2I( -17, 0 ) );
    BOOST_CHECK_EQUAL( Delta( current, first, second, AXIS::Y ), VECTOR2I( 0, 23 ) );
    BOOST_CHECK_EQUAL( Delta( target, first, second, AXIS::XY ), VECTOR2I( 0, 0 ) );

    // Overflow on a locked axis need not prevent the other axis from moving.
    const VECTOR2I distant( -1600000000, current.y );
    BOOST_CHECK_THROW( Delta( distant, first, second, AXIS::XY ), std::overflow_error );
    BOOST_CHECK_EQUAL( Delta( distant, first, second, AXIS::Y ), VECTOR2I( 0, 23 ) );
}


BOOST_AUTO_TEST_CASE( CopperFiltersFollowStackChanges )
{
    BOARD board;
    board.SetCopperLayerCount( 4 );
    BOOST_REQUIRE( board.SetLayerType( F_Cu, LT_SIGNAL ) );
    BOOST_REQUIRE( board.SetLayerType( In1_Cu, LT_POWER ) );
    BOOST_REQUIRE( board.SetLayerType( In2_Cu, LT_MIXED ) );
    BOOST_REQUIRE( board.SetLayerType( B_Cu, LT_SIGNAL ) );

    BOOST_CHECK( ( HDI::SignalLayers( board ) == LSET{ F_Cu, In2_Cu, B_Cu } ) );
    BOOST_CHECK( ( HDI::Planes( board ) == LSET{ In1_Cu } ) );

    board.SetCopperLayerCount( 2 );
    BOOST_CHECK( ( HDI::SignalLayers( board ) == LSET{ F_Cu, B_Cu } ) );
    BOOST_CHECK( HDI::Planes( board ).none() );
}


BOOST_AUTO_TEST_CASE( ViaSpanUsesPhysicalStackOrder )
{
    using namespace HDI;
    BOOST_CHECK( Span( 0, 1, 2 ) == SPAN::THROUGH );
    BOOST_CHECK( !MicroviaPair( 0, 1, 2 ) );
    BOOST_CHECK( Span( 5, 0, 6 ) == SPAN::THROUGH );
    BOOST_CHECK( Span( 0, 2, 6 ) == SPAN::BLIND );
    BOOST_CHECK( Span( 4, 5, 6 ) == SPAN::BLIND );
    BOOST_CHECK( Span( 3, 1, 6 ) == SPAN::BURIED );
    BOOST_CHECK( MicroviaPair( 5, 4, 6 ) );
    BOOST_CHECK( MicroviaPair( 2, 3, 6 ) );
    BOOST_CHECK( !MicroviaPair( 0, 2, 6 ) );
    BOOST_CHECK( Span( 3, 3, 6 ) == SPAN::NONE );
    BOOST_CHECK( Span( -1, 0, 6 ) == SPAN::NONE );
    BOOST_CHECK( !MicroviaPair( 5, 6, 6 ) );
}


BOOST_AUTO_TEST_SUITE_END()
