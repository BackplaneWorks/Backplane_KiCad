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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <algorithm>
#include <memory>

#include <board.h>
#include <board_design_settings.h>
#include <board_structure.h>
#include <pcb_track.h>
#include <router/hdi_via_span.h>


namespace
{

bool hasSpan( const std::vector<HDI_VIA_SPAN>& aSpans, PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, VIATYPE aType )
{
    return std::find( aSpans.begin(), aSpans.end(), HDI_VIA_SPAN{ aStart, aEnd, aType } ) != aSpans.end();
}


void addVia( BOARD& aBoard, PCB_LAYER_ID aTop, PCB_LAYER_ID aBottom, VIATYPE aType )
{
    PCB_VIA* via = new PCB_VIA( &aBoard );

    via->SetViaType( aType );
    via->SetLayerPair( aTop, aBottom );
    via->SetPosition( VECTOR2I( 1000000, 1000000 ) );
    aBoard.Add( via );
}


// A six layer board whose flex tail (x from 10 mm to 20 mm) carries In2 and In3 only
void addFlexTail( BOARD& aBoard )
{
    BOARD_STRUCTURE& structure = aBoard.GetBoardStructure();

    BOARD_STRUCTURE_STACK rigid;
    rigid.id = "rigid";
    rigid.copper_layers = { F_Cu, In1_Cu, In2_Cu, In3_Cu, In4_Cu, B_Cu };

    BOARD_STRUCTURE_STACK flex;
    flex.id = "flex";
    flex.kind = BOARD_STRUCTURE_STACK_KIND::FLEX;
    flex.copper_layers = { In2_Cu, In3_Cu };

    structure.stacks = { rigid, flex };

    auto box = []( int aX0, int aX1 )
               {
                   BOARD_STRUCTURE_POLYGON poly;
                   poly.outline = { { aX0, 0 }, { aX1, 0 }, { aX1, 10000000 }, { aX0, 10000000 } };
                   return poly;
               };

    BOARD_STRUCTURE_REGION rigidRegion;
    rigidRegion.id = "r1";
    rigidRegion.stack_id = "rigid";
    rigidRegion.shape = box( 0, 10000000 );

    BOARD_STRUCTURE_REGION flexRegion;
    flexRegion.id = "r2";
    flexRegion.stack_id = "flex";
    flexRegion.shape = box( 10000000, 20000000 );

    structure.regions = { rigidRegion, flexRegion };
}

} // namespace


BOOST_AUTO_TEST_SUITE( HdiViaSpan )


BOOST_AUTO_TEST_CASE( StackIndexRoundTrips )
{
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( F_Cu, 6 ), 0 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( In1_Cu, 6 ), 1 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( In4_Cu, 6 ), 4 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( B_Cu, 6 ), 5 );

    // Not in a stack of that size, or not copper at all
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( In4_Cu, 4 ), -1 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( In1_Cu, 2 ), -1 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( F_SilkS, 6 ), -1 );
    BOOST_CHECK_EQUAL( ViaSpanStackIndex( UNDEFINED_LAYER, 6 ), -1 );

    for( int count : { 2, 4, 6, 10, 32 } )
    {
        for( int index = 0; index < count; ++index )
            BOOST_CHECK_EQUAL( ViaSpanStackIndex( ViaSpanStackLayer( index, count ), count ), index );

        BOOST_CHECK_EQUAL( (int) ViaSpanStackLayer( count, count ), (int) UNDEFINED_LAYER );
        BOOST_CHECK_EQUAL( (int) ViaSpanStackLayer( -1, count ), (int) UNDEFINED_LAYER );
    }
}


BOOST_AUTO_TEST_CASE( ClassifiesByGeometry )
{
    BOOST_CHECK( ClassifyViaSpan( F_Cu, B_Cu, 6 ) == VIATYPE::THROUGH );
    BOOST_CHECK( ClassifyViaSpan( B_Cu, F_Cu, 6 ) == VIATYPE::THROUGH );

    BOOST_CHECK( ClassifyViaSpan( F_Cu, In1_Cu, 6 ) == VIATYPE::MICROVIA );
    BOOST_CHECK( ClassifyViaSpan( In2_Cu, In3_Cu, 6 ) == VIATYPE::MICROVIA );
    BOOST_CHECK( ClassifyViaSpan( B_Cu, In4_Cu, 6 ) == VIATYPE::MICROVIA );

    BOOST_CHECK( ClassifyViaSpan( F_Cu, In2_Cu, 6 ) == VIATYPE::BLIND );
    BOOST_CHECK( ClassifyViaSpan( In2_Cu, B_Cu, 6 ) == VIATYPE::BLIND );

    BOOST_CHECK( ClassifyViaSpan( In1_Cu, In4_Cu, 6 ) == VIATYPE::BURIED );
    BOOST_CHECK( ClassifyViaSpan( In3_Cu, In1_Cu, 6 ) == VIATYPE::BURIED );

    // The two layers of a two layer board are the whole stack, not a microvia
    BOOST_CHECK( ClassifyViaSpan( F_Cu, B_Cu, 2 ) == VIATYPE::THROUGH );

    // Nothing sensible to say: fall back to the via every board can have
    BOOST_CHECK( ClassifyViaSpan( F_Cu, F_Cu, 6 ) == VIATYPE::THROUGH );
    BOOST_CHECK( ClassifyViaSpan( F_Cu, In4_Cu, 4 ) == VIATYPE::THROUGH );

    // Built bottom-up, a span still reads top to bottom
    const HDI_VIA_SPAN span = MakeViaSpan( In3_Cu, F_Cu, 6 );

    BOOST_CHECK_EQUAL( (int) span.m_Start, (int) F_Cu );
    BOOST_CHECK_EQUAL( (int) span.m_End, (int) In3_Cu );
    BOOST_CHECK( span.m_Type == VIATYPE::BLIND );
}


BOOST_AUTO_TEST_CASE( CollectsPresetsAndPlacedVias )
{
    BOARD board;
    board.SetCopperLayerCount( 6 );

    // A bare board defines the through span only
    std::vector<HDI_VIA_SPAN> spans = CollectBoardViaSpans( board );

    BOOST_REQUIRE_EQUAL( spans.size(), 1u );
    BOOST_CHECK( spans[0] == ( HDI_VIA_SPAN{ F_Cu, B_Cu, VIATYPE::THROUGH } ) );

    VIA_STACK_PRESET stacked;
    stacked.m_Name = wxT( "top3" );
    stacked.m_StartLayer = F_Cu;
    stacked.m_EndLayer = In2_Cu;

    // Declared bottom-up and staggered: its hops count, runs of them do not
    VIA_STACK_PRESET staggered;
    staggered.m_Name = wxT( "bottom3" );
    staggered.m_StartLayer = B_Cu;
    staggered.m_EndLayer = In3_Cu;
    staggered.m_Staggered = true;

    board.GetDesignSettings().m_ViaStackPresets = { stacked, staggered };

    addVia( board, In1_Cu, In4_Cu, VIATYPE::BURIED );
    addVia( board, In1_Cu, In4_Cu, VIATYPE::BURIED ); // the same span twice is one span
    addVia( board, F_Cu, B_Cu, VIATYPE::THROUGH );
    addVia( board, F_Cu, In3_Cu, VIATYPE::MICROVIA ); // an unexpanded stack is not a span

    spans = CollectBoardViaSpans( board );

    BOOST_CHECK( hasSpan( spans, F_Cu, B_Cu, VIATYPE::THROUGH ) );
    BOOST_CHECK( hasSpan( spans, F_Cu, In1_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( hasSpan( spans, In1_Cu, In2_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( hasSpan( spans, F_Cu, In2_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( hasSpan( spans, In3_Cu, In4_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( hasSpan( spans, In4_Cu, B_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( !hasSpan( spans, In3_Cu, B_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK( hasSpan( spans, In1_Cu, In4_Cu, VIATYPE::BURIED ) );
    BOOST_CHECK( !hasSpan( spans, F_Cu, In3_Cu, VIATYPE::MICROVIA ) );
    BOOST_CHECK_EQUAL( spans.size(), 7u );

    // Shortest first, the through span last
    BOOST_CHECK( spans.front().m_Type == VIATYPE::MICROVIA );
    BOOST_CHECK( spans.back().m_Type == VIATYPE::THROUGH );
}


BOOST_AUTO_TEST_CASE( SelectsShortestSpanReachingBothLayers )
{
    const std::vector<HDI_VIA_SPAN> spans = {
        { F_Cu, B_Cu, VIATYPE::THROUGH },
        { F_Cu, In3_Cu, VIATYPE::BLIND },
        { F_Cu, In1_Cu, VIATYPE::MICROVIA },
        { In1_Cu, In4_Cu, VIATYPE::BURIED },
        { In1_Cu, In3_Cu, VIATYPE::BURIED },
    };

    auto pick = [&]( PCB_LAYER_ID aFrom, PCB_LAYER_ID aTo )
                {
                    return SelectViaSpan( spans, aFrom, aTo, 6 );
                };

    BOOST_REQUIRE( pick( F_Cu, In1_Cu ) );
    BOOST_CHECK( *pick( F_Cu, In1_Cu ) == spans[2] );
    BOOST_CHECK( *pick( In1_Cu, F_Cu ) == spans[2] );

    // No span ends on In2: the shortest one passing through it carries the change
    BOOST_CHECK( *pick( F_Cu, In2_Cu ) == spans[1] );
    BOOST_CHECK( *pick( In2_Cu, In3_Cu ) == spans[4] );

    // A span ending on both layers is the shortest there can be
    BOOST_CHECK( *pick( In1_Cu, In3_Cu ) == spans[4] );

    BOOST_CHECK( *pick( In2_Cu, In4_Cu ) == spans[3] );
    BOOST_CHECK( *pick( In4_Cu, B_Cu ) == spans[0] );

    BOOST_CHECK( !pick( In2_Cu, In2_Cu ) );
    BOOST_CHECK( !pick( F_Cu, F_SilkS ) );
    BOOST_CHECK( !SelectViaSpan( {}, F_Cu, B_Cu, 6 ) );
}


BOOST_AUTO_TEST_CASE( LayerChangeFollowsTheMode )
{
    const std::vector<HDI_VIA_SPAN> spans = {
        { F_Cu, In1_Cu, VIATYPE::MICROVIA },
        { In1_Cu, In4_Cu, VIATYPE::BURIED },
        { F_Cu, B_Cu, VIATYPE::THROUGH },
    };

    const LSET         all = LSET::AllCuMask( 6 );
    const HDI_VIA_SPAN through{ F_Cu, B_Cu, VIATYPE::THROUGH };

    // The stock mode never looks at the spans
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::THROUGH, spans, F_Cu, In1_Cu, 6, all ) == through );

    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::BOARD_SPANS, spans, F_Cu, In1_Cu, 6, all ) == spans[0] );
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::BOARD_SPANS, spans, In3_Cu, In2_Cu, 6, all ) == spans[1] );

    // The board has no span for it: a through via, not an invented blind one
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::BOARD_SPANS, spans, F_Cu, In2_Cu, 6, all ) == through );

    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::SMALLEST, spans, F_Cu, In2_Cu, 6, all )
                 == ( HDI_VIA_SPAN{ F_Cu, In2_Cu, VIATYPE::BLIND } ) );
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::SMALLEST, spans, In4_Cu, In3_Cu, 6, all )
                 == ( HDI_VIA_SPAN{ In3_Cu, In4_Cu, VIATYPE::MICROVIA } ) );
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::SMALLEST, spans, B_Cu, F_Cu, 6, all ) == through );
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::SMALLEST, spans, F_Cu, F_SilkS, 6, all ) == through );

    // In a region carrying In2 and In3 only, the buried span would end on copper that is
    // not there
    const LSET flex( { In2_Cu, In3_Cu } );

    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::BOARD_SPANS, spans, In2_Cu, In3_Cu, 6, flex ) == through );
    BOOST_CHECK( ViaSpanForLayerChange( VIA_SPAN_MODE::SMALLEST, spans, In2_Cu, In3_Cu, 6, flex )
                 == ( HDI_VIA_SPAN{ In2_Cu, In3_Cu, VIATYPE::MICROVIA } ) );
}


BOOST_AUTO_TEST_CASE( StackPresetCutToTheSpan )
{
    BOARD board;
    board.SetCopperLayerCount( 6 );

    VIA_STACK_PRESET staggered;
    staggered.m_Name = wxT( "staggered" );
    staggered.m_StartLayer = F_Cu;
    staggered.m_EndLayer = In3_Cu;
    staggered.m_Staggered = true;

    VIA_STACK_PRESET stacked;
    stacked.m_Name = wxT( "stacked" );
    stacked.m_StartLayer = F_Cu;
    stacked.m_EndLayer = In3_Cu;
    stacked.m_ViaSize = 250000;

    board.GetDesignSettings().m_ViaStackPresets = { staggered, stacked };

    std::optional<VIA_STACK_PRESET> run = StackPresetForSpan( board, { In1_Cu, In3_Cu, VIATYPE::MICROVIA } );

    // The staggered preset is first but cannot be routed through
    BOOST_REQUIRE( run );
    BOOST_CHECK_EQUAL( run->m_Name, wxT( "stacked" ) );
    BOOST_CHECK_EQUAL( (int) run->m_StartLayer, (int) In1_Cu );
    BOOST_CHECK_EQUAL( (int) run->m_EndLayer, (int) In3_Cu );
    BOOST_CHECK_EQUAL( run->m_ViaSize, 250000 );
    BOOST_CHECK( !run->m_Staggered );

    // One hop is a plain microvia, and the other types are not stacks
    BOOST_CHECK( !StackPresetForSpan( board, { F_Cu, In1_Cu, VIATYPE::MICROVIA } ) );
    BOOST_CHECK( !StackPresetForSpan( board, { F_Cu, In3_Cu, VIATYPE::BLIND } ) );

    // Past the end of every preset
    BOOST_CHECK( !StackPresetForSpan( board, { In2_Cu, In4_Cu, VIATYPE::MICROVIA } ) );
}


BOOST_AUTO_TEST_CASE( ExplicitViaCommandsTypeByWhereTheViaEnds )
{
    // The blind/buried command between inner layers places a buried via, either way round
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In1_Cu, In3_Cu, 6 ) == VIATYPE::BURIED );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In3_Cu, In1_Cu, 6 ) == VIATYPE::BURIED );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In2_Cu, In3_Cu, 6 ) == VIATYPE::BURIED );

    // From an outer layer it is blind. B_Cu is the last layer of the stack though its id
    // comes before In1_Cu.
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, F_Cu, In2_Cu, 6 ) == VIATYPE::BLIND );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In2_Cu, F_Cu, 6 ) == VIATYPE::BLIND );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, B_Cu, In3_Cu, 6 ) == VIATYPE::BLIND );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In3_Cu, B_Cu, 6 ) == VIATYPE::BLIND );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BURIED, In4_Cu, B_Cu, 6 ) == VIATYPE::BLIND );

    // Over the whole stack every via is a through via
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, F_Cu, B_Cu, 6 ) == VIATYPE::THROUGH );
    BOOST_CHECK( ExplicitViaType( VIATYPE::MICROVIA, B_Cu, F_Cu, 2 ) == VIATYPE::THROUGH );

    // What was asked for otherwise stands
    BOOST_CHECK( ExplicitViaType( VIATYPE::MICROVIA, F_Cu, In1_Cu, 6 ) == VIATYPE::MICROVIA );
    BOOST_CHECK( ExplicitViaType( VIATYPE::MICROVIA, In2_Cu, In3_Cu, 6 ) == VIATYPE::MICROVIA );
    BOOST_CHECK( ExplicitViaType( VIATYPE::THROUGH, In1_Cu, In2_Cu, 6 ) == VIATYPE::THROUGH );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, F_Cu, In4_Cu, 4 ) == VIATYPE::BLIND );
    BOOST_CHECK( ExplicitViaType( VIATYPE::BLIND, In1_Cu, In1_Cu, 6 ) == VIATYPE::BLIND );
}


BOOST_AUTO_TEST_CASE( MicroviaStepsOneLayerTowardThePair )
{
    // The default F/B pair: one layer in from whichever side the track is on
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_Cu, F_Cu, B_Cu, 6 ), (int) In1_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( B_Cu, F_Cu, B_Cu, 6 ), (int) In4_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( B_Cu, F_Cu, B_Cu, 4 ), (int) In2_Cu );

    // The pair given bottom first
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( B_Cu, B_Cu, F_Cu, 6 ), (int) In4_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_Cu, B_Cu, F_Cu, 6 ), (int) In1_Cu );

    // An adjacent pair is the pair itself
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( In1_Cu, F_Cu, In1_Cu, 6 ), (int) F_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( In4_Cu, In4_Cu, B_Cu, 6 ), (int) B_Cu );

    // From a layer outside the pair, toward the pair's top
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( In2_Cu, F_Cu, B_Cu, 6 ), (int) In1_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( In1_Cu, In3_Cu, B_Cu, 6 ), (int) In2_Cu );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( B_Cu, In1_Cu, In2_Cu, 6 ), (int) In4_Cu );

    // On a two layer board the only step is across it
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_Cu, F_Cu, B_Cu, 2 ), (int) B_Cu );

    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_Cu, F_Cu, F_Cu, 6 ), (int) UNDEFINED_LAYER );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_SilkS, F_Cu, B_Cu, 6 ), (int) UNDEFINED_LAYER );
    BOOST_CHECK_EQUAL( (int) MicroviaTargetLayer( F_Cu, F_Cu, In4_Cu, 4 ), (int) UNDEFINED_LAYER );
}


BOOST_AUTO_TEST_CASE( RegionCopperFollowsTheSubStack )
{
    BOARD board;
    board.SetCopperLayerCount( 6 );

    const LSET all = LSET::AllCuMask( 6 );

    // No physical structure: every enabled copper layer, everywhere
    BOOST_CHECK( RegionCopperLayers( board, VECTOR2I( 15000000, 5000000 ) ) == all );

    addFlexTail( board );

    BOOST_CHECK( RegionCopperLayers( board, VECTOR2I( 5000000, 5000000 ) ) == all );
    BOOST_CHECK( RegionCopperLayers( board, VECTOR2I( 15000000, 5000000 ) ) == LSET( { In2_Cu, In3_Cu } ) );

    // Outside every region nothing is known, so nothing is withheld
    BOOST_CHECK( RegionCopperLayers( board, VECTOR2I( 50000000, 5000000 ) ) == all );

    // A sub-stack naming layers the board has since lost
    board.SetCopperLayerCount( 2 );
    BOOST_CHECK( RegionCopperLayers( board, VECTOR2I( 15000000, 5000000 ) ) == LSET::AllCuMask( 2 ) );
}


BOOST_AUTO_TEST_SUITE_END()
