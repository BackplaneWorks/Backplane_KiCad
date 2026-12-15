/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <boost/test/unit_test.hpp>

#include <kiid.h>
#include <snap/smart_guides.h>
#include <snap/snap_resolver.h>
#include <settings/snap_settings.h>

#include <board.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_shape.h>
#include <tools/pcb_grid_helper.h>
#include <tools/pcb_midpoint.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <utility>
#include <vector>


namespace
{
using CLOCK = SNAP_SMART_GUIDES::CLOCK;

SNAP_SMART_GUIDE_REFERENCE reference( const char* aName, const VECTOR2I& aPosition )
{
    return { { SNAP_ID_KIND::INTRINSIC_ANCHOR, KIID::FromName( aName ).AsBytes(), 0, 0 }, aPosition };
}


SNAP_SOURCE_CONTEXT dragAt( const VECTOR2I& aPoint )
{
    SNAP_SOURCE_CONTEXT context;
    context.profile = SNAP_EDITOR_PROFILE::RIGID_PLACEMENT;
    context.sourcePoint = aPoint;
    return context;
}


SNAP_RESULT resolve( const SNAP_SOURCE_CONTEXT& aContext, std::vector<SNAP_CANDIDATE> aCandidates )
{
    SNAP_RESOLVER resolver;

    for( SNAP_CANDIDATE& candidate : aCandidates )
        resolver.AddCandidate( std::move( candidate ) );

    // The test must not depend on how loaded the host is
    resolver.SetDeadline( std::chrono::hours( 1 ) );
    return resolver.Resolve( aContext );
}


size_t countKind( const std::vector<SNAP_CANDIDATE>& aCandidates, SNAP_ID_KIND aKind )
{
    return std::count_if( aCandidates.begin(), aCandidates.end(),
                          [&]( const SNAP_CANDIDATE& aCandidate )
                          {
                              return aCandidate.id.kind == aKind;
                          } );
}


bool holds( const SNAP_SMART_GUIDES& aGuides, const char* aName )
{
    const SNAP_TARGET_ID target = KIID::FromName( aName ).AsBytes();

    return std::any_of( aGuides.References().begin(), aGuides.References().end(),
                        [&]( const SNAP_SMART_GUIDE_REFERENCE& aReference )
                        {
                            return aReference.id.target == target;
                        } );
}
} // namespace


BOOST_AUTO_TEST_SUITE( SmartGuides )


BOOST_AUTO_TEST_CASE( DefaultsAreOnWithASaneTolerance )
{
    SNAP_INFERENCE_SETTINGS settings;

    BOOST_CHECK( settings.smartGuides );
    BOOST_CHECK_GE( settings.smartGuideTolerance, SNAP_SMART_GUIDE_TOLERANCE_MIN );
    BOOST_CHECK_LE( settings.smartGuideTolerance, SNAP_SMART_GUIDE_TOLERANCE_MAX );
}


BOOST_AUTO_TEST_CASE( FourthDistinctReferenceEvictsTheOldest )
{
    SNAP_SMART_GUIDES guides;

    BOOST_CHECK_EQUAL( guides.Capacity(), 3u );
    BOOST_CHECK( guides.Acquire( reference( "a", { 0, 0 } ) ) );
    BOOST_CHECK( guides.Acquire( reference( "b", { 10, 0 } ) ) );
    BOOST_CHECK( guides.Acquire( reference( "c", { 20, 0 } ) ) );
    BOOST_REQUIRE_EQUAL( guides.References().size(), 3u );

    BOOST_CHECK( guides.Acquire( reference( "d", { 30, 0 } ) ) );
    BOOST_REQUIRE_EQUAL( guides.References().size(), 3u );
    BOOST_CHECK( !holds( guides, "a" ) );
    BOOST_CHECK( holds( guides, "b" ) );
    BOOST_CHECK( holds( guides, "c" ) );
    BOOST_CHECK( holds( guides, "d" ) );

    // Most recent first
    BOOST_CHECK( guides.References().front().position == VECTOR2I( 30, 0 ) );
}


BOOST_AUTO_TEST_CASE( ReacquiringRefreshesRecencyInsteadOfDuplicating )
{
    SNAP_SMART_GUIDES guides;

    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 10, 0 } ) );
    guides.Acquire( reference( "c", { 20, 0 } ) );

    // "a" was the oldest; touching it again must protect it from the next eviction
    BOOST_CHECK( guides.Acquire( reference( "a", { 0, 0 } ) ) );
    BOOST_REQUIRE_EQUAL( guides.References().size(), 3u );

    // Already the most recent and unmoved: nothing changed
    BOOST_CHECK( !guides.Acquire( reference( "a", { 0, 0 } ) ) );

    guides.Acquire( reference( "d", { 30, 0 } ) );
    BOOST_CHECK( holds( guides, "a" ) );
    BOOST_CHECK( !holds( guides, "b" ) );

    // A reference that moved is updated in place
    BOOST_CHECK( guides.Acquire( reference( "d", { 31, 0 } ) ) );
    BOOST_CHECK( guides.References().front().position == VECTOR2I( 31, 0 ) );
    BOOST_CHECK_EQUAL( guides.References().size(), 3u );
}


BOOST_AUTO_TEST_CASE( CapacityShrinksAndZeroHoldsNothing )
{
    SNAP_SMART_GUIDES guides;

    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 10, 0 } ) );
    guides.Acquire( reference( "c", { 20, 0 } ) );

    guides.SetCapacity( 2 );
    BOOST_REQUIRE_EQUAL( guides.References().size(), 2u );
    BOOST_CHECK( !holds( guides, "a" ) );

    guides.SetCapacity( 0 );
    BOOST_CHECK( guides.References().empty() );
    BOOST_CHECK( !guides.Acquire( reference( "e", { 0, 0 } ) ) );
    BOOST_CHECK( guides.References().empty() );
}


BOOST_AUTO_TEST_CASE( BrushAcquiresOnlyAfterTheDwell )
{
    SNAP_SMART_GUIDES                       guides;
    const std::vector<SNAP_SMART_GUIDE_REFERENCE> nearby = { reference( "pad", { 1000, 1000 } ) };
    const CLOCK::time_point                 start{};

    guides.SetDwell( std::chrono::milliseconds( 100 ) );

    BOOST_CHECK( !guides.Brush( { 1000, 1000 }, nearby, 50, start ) );
    BOOST_CHECK( !guides.Brush( { 1001, 1000 }, nearby, 50, start + std::chrono::milliseconds( 99 ) ) );
    BOOST_CHECK( guides.References().empty() );

    BOOST_CHECK( guides.Brush( { 1002, 1000 }, nearby, 50, start + std::chrono::milliseconds( 100 ) ) );
    BOOST_CHECK( holds( guides, "pad" ) );
}


BOOST_AUTO_TEST_CASE( SweepingPastAPointDoesNotAcquireIt )
{
    SNAP_SMART_GUIDES                       guides;
    const std::vector<SNAP_SMART_GUIDE_REFERENCE> nearby = { reference( "pad", { 1000, 1000 } ) };
    const CLOCK::time_point                 start{};

    guides.SetDwell( std::chrono::milliseconds( 100 ) );

    BOOST_CHECK( !guides.Brush( { 1000, 1000 }, nearby, 50, start ) );

    // Leaving the point restarts the dwell, however long ago it was first touched
    BOOST_CHECK( !guides.Brush( { 5000, 1000 }, nearby, 50, start + std::chrono::milliseconds( 50 ) ) );
    BOOST_CHECK( !guides.Brush( { 1000, 1000 }, nearby, 50, start + std::chrono::milliseconds( 120 ) ) );
    BOOST_CHECK( guides.References().empty() );

    BOOST_CHECK( guides.Brush( { 1000, 1000 }, nearby, 50, start + std::chrono::milliseconds( 220 ) ) );
}


BOOST_AUTO_TEST_CASE( BrushCaptureRadiusIsInclusive )
{
    const std::vector<SNAP_SMART_GUIDE_REFERENCE> nearby = { reference( "pad", { 0, 0 } ) };

    SNAP_SMART_GUIDES atRadius;
    atRadius.SetDwell( CLOCK::duration::zero() );
    BOOST_CHECK( atRadius.Brush( { 50, 0 }, nearby, 50, {} ) );

    SNAP_SMART_GUIDES justOutside;
    justOutside.SetDwell( CLOCK::duration::zero() );
    BOOST_CHECK( !justOutside.Brush( { 51, 0 }, nearby, 50, {} ) );
    BOOST_CHECK( justOutside.References().empty() );
}


BOOST_AUTO_TEST_CASE( BrushPicksTheNearestOfSeveralPoints )
{
    SNAP_SMART_GUIDES guides;
    guides.SetDwell( CLOCK::duration::zero() );

    BOOST_CHECK( guides.Brush( { 40, 0 }, { reference( "far", { 0, 0 } ), reference( "near", { 60, 0 } ) }, 50, {} ) );
    BOOST_REQUIRE_EQUAL( guides.References().size(), 1u );
    BOOST_CHECK( holds( guides, "near" ) );
}


BOOST_AUTO_TEST_CASE( MidpointTruncatesTowardZeroLikeTheCenterCommand )
{
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { 0, 0 }, { 10, 20 } ) == VECTOR2I( 5, 10 ) );
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { 0, 0 }, { 3, 7 } ) == VECTOR2I( 1, 3 ) );

    // Negative odd sums round toward zero, not toward minus infinity
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { -3, -7 }, { 0, 0 } ) == VECTOR2I( -1, -3 ) );
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { -5, 2 }, { 2, -5 } ) == VECTOR2I( -1, -1 ) );

    // No overflow at the ends of the coordinate space
    const int max = std::numeric_limits<int>::max();
    const int min = std::numeric_limits<int>::min();
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { max, max }, { max - 2, max } ) == VECTOR2I( max - 1, max ) );
    BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( { min, max }, { max, min } ) == VECTOR2I( 0, 0 ) );

    // Dragging onto the guide and running the command must agree
    const std::vector<std::pair<VECTOR2I, VECTOR2I>> pairs = { { { -3, -7 }, { 0, 0 } },
                                                               { { 1, 2 }, { 4, 9 } },
                                                               { { -11, 5 }, { 6, -2 } } };

    for( const auto& [a, b] : pairs )
    {
        BOOST_CHECK( SNAP_SMART_GUIDES::Midpoint( a, b ) == PCB_MIDPOINT::Center( a, b ) );
    }
}


BOOST_AUTO_TEST_CASE( ToleranceIsInclusiveAtTheThreshold )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 5000 } ) );

    // Exactly at the tolerance on x, far away on y: one vertical guide
    std::vector<SNAP_CANDIDATE> atThreshold = guides.Collect( dragAt( { 1100, 0 } ), {}, 100 );
    BOOST_REQUIRE_EQUAL( atThreshold.size(), 1u );
    BOOST_CHECK( atThreshold.front().id.kind == SNAP_ID_KIND::SMART_GUIDE_X );
    BOOST_CHECK( SNAP_SMART_GUIDES::IsSmartGuide( atThreshold.front().id ) );
    BOOST_CHECK_CLOSE( atThreshold.front().normalizedScreenResidual, 1.0, 1e-9 );

    // One unit further and nothing is offered
    BOOST_CHECK( guides.Collect( dragAt( { 1101, 0 } ), {}, 100 ).empty() );
    BOOST_CHECK( guides.Collect( dragAt( { 899, 0 } ), {}, 100 ).empty() );
    BOOST_CHECK_EQUAL( guides.Collect( dragAt( { 900, 0 } ), {}, 100 ).size(), 1u );
}


BOOST_AUTO_TEST_CASE( OneReferenceSnapsOneAxisAndLeavesTheOtherFree )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 5000 } ) );

    const SNAP_SOURCE_CONTEXT context = dragAt( { 1040, 123 } );
    const SNAP_RESULT         result = resolve( context, guides.Collect( context, {}, 100 ) );

    BOOST_CHECK_EQUAL( result.status, SNAP_RESULT_STATUS::SUCCESS );
    BOOST_CHECK( result.position == VECTOR2I( 1000, 123 ) );
    BOOST_CHECK_EQUAL( result.remainingDof, 1 );
    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_X );
}


BOOST_AUTO_TEST_CASE( TwoReferencesPinBothAxes )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "left", { 1000, 9000 } ) );
    guides.Acquire( reference( "top", { 9000, 2000 } ) );

    // Near the vertical through "left" and the horizontal through "top"
    const SNAP_SOURCE_CONTEXT context = dragAt( { 1030, 1960 } );
    const SNAP_RESULT         result = resolve( context, guides.Collect( context, {}, 100, 0, false ) );

    BOOST_CHECK( result.position == VECTOR2I( 1000, 2000 ) );
    BOOST_CHECK_EQUAL( result.remainingDof, 0 );
    BOOST_CHECK_EQUAL( result.accepted.size(), 2u );
}


BOOST_AUTO_TEST_CASE( PairOfReferencesOffersTheirMidpoint )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 2000, 1000 } ) );

    const SNAP_SOURCE_CONTEXT         context = dragAt( { 1030, 480 } );
    const std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 100 );

    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_MIDPOINT_X ), 1u );
    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_MIDPOINT_Y ), 1u );
    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_GUIDE_X ), 0u );

    const SNAP_RESULT result = resolve( context, candidates );
    BOOST_CHECK( result.position == VECTOR2I( 1000, 500 ) );
    BOOST_CHECK_EQUAL( result.remainingDof, 0 );

    // Midpoints can be turned off without losing the direct guides
    BOOST_CHECK( guides.Collect( context, {}, 100, 0, false ).empty() );
}


BOOST_AUTO_TEST_CASE( NegativeOddMidpointLandsOnTheTruncatedCoordinate )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { -3, -7 } ) );
    guides.Acquire( reference( "b", { 0, 0 } ) );

    // Close to both references too; the resolver may take any exact guide per axis, but the
    // midpoint candidates themselves must sit on (-1, -3)
    const SNAP_SOURCE_CONTEXT         context = dragAt( { -1, -3 } );
    const std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 0 );

    BOOST_REQUIRE_EQUAL( candidates.size(), 2u );

    for( const SNAP_CANDIDATE& candidate : candidates )
    {
        if( candidate.id.kind == SNAP_ID_KIND::SMART_MIDPOINT_X )
            BOOST_CHECK_EQUAL( candidate.origin.x, -1.0 );
        else if( candidate.id.kind == SNAP_ID_KIND::SMART_MIDPOINT_Y )
            BOOST_CHECK_EQUAL( candidate.origin.y, -3.0 );
        else
            BOOST_ERROR( "unexpected candidate kind" );
    }
}


BOOST_AUTO_TEST_CASE( ThreeReferencesOfferThreeMidpoints )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 2000, 0 } ) );
    guides.Acquire( reference( "c", { 6000, 0 } ) );

    // All three share y = 0, so three direct and three midpoint guides are horizontal there
    const std::vector<SNAP_CANDIDATE> candidates = guides.Collect( dragAt( { 100000, 10 } ), {}, 50 );

    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_GUIDE_Y ), 3u );
    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_MIDPOINT_Y ), 3u );

    // Vertical midpoints at x = 1000, 3000 and 4000
    for( int x : { 1000, 3000, 4000 } )
    {
        const std::vector<SNAP_CANDIDATE> vertical = guides.Collect( dragAt( { x + 5, 100000 } ), {}, 50 );

        BOOST_CHECK_EQUAL( countKind( vertical, SNAP_ID_KIND::SMART_MIDPOINT_X ), 1u );
        BOOST_CHECK_EQUAL( vertical.front().origin.x, static_cast<double>( x ) );
    }
}


BOOST_AUTO_TEST_CASE( AnyMovingPointMayLandOnAGuide )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 50000 } ) );

    // The cursor is 300 right of the guide, but the object's centre trails it by 320
    const SNAP_SOURCE_CONTEXT context = dragAt( { 1300, 0 } );
    const std::vector<VECTOR2I> movingPoints = { { 1300, 0 }, { 980, 40 } };
    const SNAP_RESULT           result = resolve( context, guides.Collect( context, movingPoints, 100 ) );

    // The cursor moves by what the centre needs, so the centre ends on x = 1000
    BOOST_CHECK( result.position == VECTOR2I( 1320, 0 ) );
}


BOOST_AUTO_TEST_CASE( GuidesOutrankTheGridOnTheirAxisOnly )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1003, 50000 } ) );

    const SNAP_SOURCE_CONTEXT   context = dragAt( { 1040, 260 } );
    std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 100 );

    candidates.push_back( SNAP_CANDIDATE::AxisX( { SNAP_ID_KIND::GRID_X }, SNAP_PRIORITY_TIER::GRID,
                                                 SNAP_CANDIDATE_SUBTYPE::GRID_AXIS, 1000, 0.1 ) );
    candidates.push_back( SNAP_CANDIDATE::AxisY( { SNAP_ID_KIND::GRID_Y }, SNAP_PRIORITY_TIER::GRID,
                                                 SNAP_CANDIDATE_SUBTYPE::GRID_AXIS, 250, 0.1 ) );

    const SNAP_RESULT result = resolve( context, candidates );

    // Off-grid x from the reference, on-grid y from the grid
    BOOST_CHECK( result.position == VECTOR2I( 1003, 250 ) );
}


BOOST_AUTO_TEST_CASE( GuidesOutrankPlainBoundsAlignment )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 50000 } ) );

    const SNAP_SOURCE_CONTEXT   context = dragAt( { 1040, 0 } );
    std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 100 );

    // An unrelated object's edge, closer to the cursor than the acquired reference
    SNAP_CANDIDATE bounds = SNAP_CANDIDATE::AxisX( { SNAP_ID_KIND::BOUNDS_X, KIID::FromName( "other" ).AsBytes() },
                                                   SNAP_PRIORITY_TIER::OBJECT, SNAP_CANDIDATE_SUBTYPE::BBOX_LAYOUT,
                                                   1050, 0.01 );
    bounds.relation = SNAP_RELATION::BBOX_ALIGNMENT;
    candidates.push_back( bounds );

    BOOST_CHECK( resolve( context, candidates ).position == VECTOR2I( 1000, 0 ) );
}


BOOST_AUTO_TEST_CASE( GuidesAreDrawnFromTheReferenceThroughTheMovingPoint )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 1000, 5000 } ) );

    std::vector<SNAP_CANDIDATE> direct = guides.Collect( dragAt( { 1010, 200 } ), {}, 100, 30 );
    BOOST_REQUIRE_EQUAL( direct.size(), 1u );
    BOOST_REQUIRE_EQUAL( direct.front().guides.size(), 1u );

    const SNAP_GUIDE& line = direct.front().guides.front();
    BOOST_CHECK( line.style == SNAP_GUIDE_STYLE::INFERENCE_LINE );
    BOOST_CHECK( line.start == VECTOR2I( 1000, 170 ) );
    BOOST_CHECK( line.end == VECTOR2I( 1000, 5030 ) );

    // A midpoint guide also shows which two references it lies between
    guides.Acquire( reference( "b", { 3000, 5000 } ) );

    std::vector<SNAP_CANDIDATE> midpoint = guides.Collect( dragAt( { 2010, 200 } ), {}, 100, 30 );
    BOOST_REQUIRE_EQUAL( midpoint.size(), 1u );
    BOOST_REQUIRE_EQUAL( midpoint.front().guides.size(), 2u );
    BOOST_CHECK( midpoint.front().guides[0].style == SNAP_GUIDE_STYLE::INFERENCE_LINE );
    BOOST_CHECK( midpoint.front().guides[0].start.x == 2000 );
    BOOST_CHECK( midpoint.front().guides[1].style == SNAP_GUIDE_STYLE::INFERENCE_SPAN );

    const SNAP_GUIDE& span = midpoint.front().guides[1];
    BOOST_CHECK( ( span.start == VECTOR2I( 1000, 5000 ) && span.end == VECTOR2I( 3000, 5000 ) )
                 || ( span.start == VECTOR2I( 3000, 5000 ) && span.end == VECTOR2I( 1000, 5000 ) ) );
}


BOOST_AUTO_TEST_CASE( CandidateIdsAreStableAcrossFrames )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 1000, 5000 } ) );
    guides.Acquire( reference( "b", { 3000, 5000 } ) );

    const auto ids = [&]( const VECTOR2I& aCursor )
    {
        std::vector<SNAP_STABLE_ID> result;

        for( const SNAP_CANDIDATE& candidate : guides.Collect( dragAt( aCursor ), {}, 100 ) )
            result.push_back( candidate.id );

        std::sort( result.begin(), result.end() );
        return result;
    };

    // The resolver's hysteresis keys on the id, so the same guide must keep it as the cursor moves
    BOOST_CHECK( ids( { 2010, 200 } ) == ids( { 1990, 900 } ) );
    BOOST_CHECK( ids( { 2010, 200 } ) != ids( { 1010, 200 } ) );

    // ... and whichever of the pair was acquired first
    SNAP_SMART_GUIDES reversed;
    reversed.Acquire( reference( "b", { 3000, 5000 } ) );
    reversed.Acquire( reference( "a", { 1000, 5000 } ) );

    std::vector<SNAP_CANDIDATE> other = reversed.Collect( dragAt( { 2010, 200 } ), {}, 100 );
    BOOST_REQUIRE_EQUAL( other.size(), 1u );
    BOOST_CHECK( ids( { 2010, 200 } ).front() == other.front().id );
}


BOOST_AUTO_TEST_CASE( TheMovingItemIsNeverItsOwnReference )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "self", { 1000, 5000 } ) );

    SNAP_SOURCE_CONTEXT context = dragAt( { 1010, 200 } );
    context.movingItem = SNAP_STABLE_ID{ SNAP_ID_KIND::ITEM_GEOMETRY, KIID::FromName( "self" ).AsBytes() };

    BOOST_CHECK( guides.Collect( context, {}, 100 ).empty() );
}


BOOST_AUTO_TEST_CASE( ClearForgetsReferencesAndThePendingDwell )
{
    SNAP_SMART_GUIDES                       guides;
    const std::vector<SNAP_SMART_GUIDE_REFERENCE> nearby = { reference( "pad", { 0, 0 } ) };
    const CLOCK::time_point                 start{};

    guides.Acquire( reference( "a", { 5, 5 } ) );
    guides.SetDwell( std::chrono::milliseconds( 100 ) );
    guides.Brush( { 0, 0 }, nearby, 50, start );
    guides.Clear();

    BOOST_CHECK( guides.References().empty() );
    BOOST_CHECK( guides.Collect( dragAt( { 5, 5 } ), {}, 100 ).empty() );

    // The dwell starts over
    BOOST_CHECK( !guides.Brush( { 0, 0 }, nearby, 50, start + std::chrono::milliseconds( 200 ) ) );
}


BOOST_AUTO_TEST_CASE( BoardItemsPublishTheirAcquirablePoints )
{
    BOARD     board;
    FOOTPRINT footprint( &board );
    footprint.SetPosition( { 10000, 20000 } );

    PAD pad( &footprint );
    pad.SetPosition( { 12000, 20000 } );

    const std::vector<SNAP_SMART_GUIDE_REFERENCE> padPoints = PCB_GRID_HELPER::SmartGuideReferences( pad, false );
    BOOST_REQUIRE_EQUAL( padPoints.size(), 1u );
    BOOST_CHECK( padPoints.front().position == VECTOR2I( 12000, 20000 ) );
    BOOST_CHECK( padPoints.front().id.target == pad.m_Uuid.AsBytes() );

    // In the board editor a footprint offers at least its origin; inside the footprint editor
    // the footprint is the canvas and offers nothing
    const std::vector<SNAP_SMART_GUIDE_REFERENCE> fpPoints = PCB_GRID_HELPER::SmartGuideReferences( footprint, false );
    BOOST_REQUIRE( !fpPoints.empty() );
    BOOST_CHECK( fpPoints.front().position == VECTOR2I( 10000, 20000 ) );
    BOOST_CHECK( PCB_GRID_HELPER::SmartGuideReferences( footprint, true ).empty() );

    PCB_SHAPE rect( &board, SHAPE_T::RECTANGLE );
    rect.SetStart( { 0, 0 } );
    rect.SetEnd( { 4000, 2000 } );
    rect.SetWidth( 0 );

    std::vector<VECTOR2I> rectPoints;

    for( const SNAP_SMART_GUIDE_REFERENCE& point : PCB_GRID_HELPER::SmartGuideReferences( rect, false ) )
        rectPoints.push_back( point.position );

    // Centre, and the middle of each side
    for( const VECTOR2I& expected : { VECTOR2I( 2000, 1000 ), VECTOR2I( 0, 1000 ), VECTOR2I( 4000, 1000 ),
                                      VECTOR2I( 2000, 0 ), VECTOR2I( 2000, 2000 ) } )
    {
        BOOST_CHECK_MESSAGE( std::find( rectPoints.begin(), rectPoints.end(), expected ) != rectPoints.end(),
                             "missing (" << expected.x << ", " << expected.y << ")" );
    }

    PCB_SHAPE segment( &board, SHAPE_T::SEGMENT );
    segment.SetStart( { 100, 100 } );
    segment.SetEnd( { 900, 500 } );

    std::vector<VECTOR2I> segmentPoints;

    for( const SNAP_SMART_GUIDE_REFERENCE& point : PCB_GRID_HELPER::SmartGuideReferences( segment, false ) )
        segmentPoints.push_back( point.position );

    BOOST_CHECK( std::find( segmentPoints.begin(), segmentPoints.end(), VECTOR2I( 100, 100 ) ) != segmentPoints.end() );
    BOOST_CHECK( std::find( segmentPoints.begin(), segmentPoints.end(), VECTOR2I( 900, 500 ) ) != segmentPoints.end() );

    // Every point of one item has its own identity
    std::vector<SNAP_STABLE_ID> ids;

    for( const SNAP_SMART_GUIDE_REFERENCE& point : PCB_GRID_HELPER::SmartGuideReferences( rect, false ) )
        ids.push_back( point.id );

    std::sort( ids.begin(), ids.end() );
    BOOST_CHECK( std::adjacent_find( ids.begin(), ids.end() ) == ids.end() );
}


namespace
{
const SNAP_SMART_GUIDE_DIAGONALS DIAGONALS_ON = SNAP_SMART_GUIDE_DIAGONALS::ON;
const SNAP_SMART_GUIDE_DIAGONALS DIAGONALS_PREFERRED = SNAP_SMART_GUIDE_DIAGONALS::PREFERRED;


bool accepted( const SNAP_RESULT& aResult, SNAP_ID_KIND aKind )
{
    return std::any_of( aResult.accepted.begin(), aResult.accepted.end(),
                        [&]( const SNAP_STABLE_ID& aId )
                        {
                            return aId.kind == aKind;
                        } );
}
} // namespace


BOOST_AUTO_TEST_CASE( DiagonalGuidesAreOnlyOfferedOnRequest )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 4000, 2000 } ) );

    const SNAP_SOURCE_CONTEXT context = dragAt( { 5030, 5000 } );

    for( const SNAP_CANDIDATE& candidate : guides.Collect( context, {}, 100 ) )
    {
        BOOST_CHECK( candidate.id.kind != SNAP_ID_KIND::SMART_GUIDE_DIAGONAL );
        BOOST_CHECK( candidate.id.kind != SNAP_ID_KIND::SMART_GUIDE_COLLINEAR );
        BOOST_CHECK( candidate.id.kind != SNAP_ID_KIND::SMART_GUIDE_PERPENDICULAR );
    }

    BOOST_CHECK( SNAP_SMART_GUIDES::IsSmartGuide( { SNAP_ID_KIND::SMART_GUIDE_DIAGONAL } ) );
    BOOST_CHECK( SNAP_SMART_GUIDES::IsSmartGuide( { SNAP_ID_KIND::SMART_GUIDE_COLLINEAR } ) );
    BOOST_CHECK( SNAP_SMART_GUIDES::IsSmartGuide( { SNAP_ID_KIND::SMART_GUIDE_PERPENDICULAR } ) );
}


BOOST_AUTO_TEST_CASE( ReferenceOffersBothFortyFiveDegreeGuides )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 1000 } ) );

    // Far down the rising diagonal, where neither the horizontal nor the vertical reaches
    SNAP_SOURCE_CONTEXT context = dragAt( { 5030, 5000 } );
    SNAP_RESULT         result = resolve( context, guides.Collect( context, {}, 100, 0, true, DIAGONALS_ON ) );

    BOOST_CHECK_EQUAL( result.status, SNAP_RESULT_STATUS::SUCCESS );
    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_DIAGONAL );
    BOOST_CHECK_EQUAL( result.accepted.front().solutionBranch, 0 );
    BOOST_CHECK( result.position == VECTOR2I( 5015, 5015 ) );
    BOOST_CHECK_EQUAL( result.remainingDof, 1 );

    // And the falling one
    context = dragAt( { 5000, -2960 } );
    result = resolve( context, guides.Collect( context, {}, 100, 0, true, DIAGONALS_ON ) );

    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_DIAGONAL );
    BOOST_CHECK_EQUAL( result.accepted.front().solutionBranch, 1 );
    BOOST_CHECK( result.position == VECTOR2I( 4980, -2980 ) );

    // Out of reach of both, nothing holds
    context = dragAt( { 5200, 5000 } );
    result = resolve( context, guides.Collect( context, {}, 100, 0, true, DIAGONALS_ON ) );

    BOOST_CHECK( result.accepted.empty() );
    BOOST_CHECK( result.position == VECTOR2I( 5200, 5000 ) );
}


BOOST_AUTO_TEST_CASE( DiagonalGuideLeavesTheGridItsShare )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 1000 } ) );

    const SNAP_SOURCE_CONTEXT   context = dragAt( { 5030, 5000 } );
    std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 100, 0, true, DIAGONALS_ON );

    candidates.push_back( SNAP_CANDIDATE::AxisX( { SNAP_ID_KIND::GRID_X }, SNAP_PRIORITY_TIER::GRID,
                                                 SNAP_CANDIDATE_SUBTYPE::GRID_AXIS, 5000, 0.1 ) );
    candidates.push_back( SNAP_CANDIDATE::AxisY( { SNAP_ID_KIND::GRID_Y }, SNAP_PRIORITY_TIER::GRID,
                                                 SNAP_CANDIDATE_SUBTYPE::GRID_AXIS, 5250, 0.1 ) );

    const SNAP_RESULT result = resolve( context, candidates );

    // On the diagonal, at the grid line it crosses
    BOOST_CHECK( accepted( result, SNAP_ID_KIND::SMART_GUIDE_DIAGONAL ) );
    BOOST_CHECK( result.position == VECTOR2I( 5000, 5000 ) );
}


BOOST_AUTO_TEST_CASE( HorizontalAndVerticalComeBeforeDiagonal )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "row", { 0, 0 } ) );
    guides.Acquire( reference( "corner", { 1000, -1000 } ) );

    // 40 from the horizontal through "row", only 28 from the rising diagonal through "corner"
    const SNAP_SOURCE_CONTEXT context = dragAt( { 2000, 40 } );
    SNAP_RESULT result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_REQUIRE( !result.accepted.empty() );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_Y );
    BOOST_CHECK_EQUAL( result.position.y, 0 );

    // The diagonal still holds alongside, where it crosses the horizontal
    BOOST_CHECK( accepted( result, SNAP_ID_KIND::SMART_GUIDE_DIAGONAL ) );
    BOOST_CHECK( result.position == VECTOR2I( 2000, 0 ) );

    // Asking for the diagonals puts them first
    result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_PREFERRED ) );

    BOOST_REQUIRE( !result.accepted.empty() );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_DIAGONAL );
}


BOOST_AUTO_TEST_CASE( HorizontalWinsWhereADiagonalWouldPullAway )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 10000, 1000 } ) );

    // 60 from the horizontal through "a" and 10 from the line a-b, which crosses that horizontal
    // 500 away at "a" itself
    const SNAP_SOURCE_CONTEXT context = dragAt( { 500, 60 } );
    const SNAP_RESULT result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_CHECK( accepted( result, SNAP_ID_KIND::SMART_GUIDE_Y ) );
    BOOST_CHECK( !accepted( result, SNAP_ID_KIND::SMART_GUIDE_COLLINEAR ) );
    BOOST_CHECK( result.position == VECTOR2I( 500, 0 ) );
}


BOOST_AUTO_TEST_CASE( TwoReferencesOfferTheLineThroughThem )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 4000, 2000 } ) );

    // Beyond "b" on the line through both, 45 off it
    const SNAP_SOURCE_CONTEXT context = dragAt( { 8000, 4050 } );
    const SNAP_RESULT result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_COLLINEAR );
    BOOST_CHECK_LE( std::abs( result.position.x - 2 * result.position.y ), 4 );
    BOOST_CHECK_LE( ( result.position - VECTOR2I( 8020, 4010 ) ).EuclideanNorm(), 2 );
    BOOST_CHECK_EQUAL( result.remainingDof, 1 );
}


BOOST_AUTO_TEST_CASE( TwoReferencesOfferThePerpendicularAtEachEnd )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 4000, 2000 } ) );

    // The line across a-b at "a" runs through (-2000, 4000)
    SNAP_SOURCE_CONTEXT context = dragAt( { -1960, 4000 } );
    SNAP_RESULT result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_PERPENDICULAR );
    BOOST_CHECK_LE( std::abs( 2 * result.position.x + result.position.y ), 4 );

    const SNAP_STABLE_ID atA = result.accepted.front();

    // The one at "b" runs through (2000, 6000)
    context = dragAt( { 2040, 6000 } );
    result = resolve( context, guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_REQUIRE_EQUAL( result.accepted.size(), 1u );
    BOOST_CHECK( result.accepted.front().kind == SNAP_ID_KIND::SMART_GUIDE_PERPENDICULAR );
    BOOST_CHECK_LE( std::abs( 2 * ( result.position.x - 4000 ) + ( result.position.y - 2000 ) ), 4 );
    BOOST_CHECK( result.accepted.front().solutionBranch != atA.solutionBranch );

    // The span between the two references is drawn with it
    BOOST_CHECK( std::any_of( result.guides.begin(), result.guides.end(),
                              []( const SNAP_GUIDE& aGuide )
                              {
                                  return aGuide.style == SNAP_GUIDE_STYLE::INFERENCE_SPAN;
                              } ) );
}


BOOST_AUTO_TEST_CASE( TwoPointGuideIdsDoNotDependOnAcquisitionOrder )
{
    const SNAP_SOURCE_CONTEXT context = dragAt( { 8000, 4050 } );

    SNAP_SMART_GUIDES forward;
    forward.Acquire( reference( "a", { 0, 0 } ) );
    forward.Acquire( reference( "b", { 4000, 2000 } ) );

    SNAP_SMART_GUIDES backward;
    backward.Acquire( reference( "b", { 4000, 2000 } ) );
    backward.Acquire( reference( "a", { 0, 0 } ) );

    const SNAP_RESULT first = resolve( context, forward.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );
    const SNAP_RESULT second = resolve( context, backward.Collect( context, {}, 100, 0, false, DIAGONALS_ON ) );

    BOOST_REQUIRE_EQUAL( first.accepted.size(), 1u );
    BOOST_REQUIRE_EQUAL( second.accepted.size(), 1u );
    BOOST_CHECK( first.accepted.front() == second.accepted.front() );
    BOOST_CHECK( first.position == second.position );
}


BOOST_AUTO_TEST_CASE( PairAlongAnAxisOffersNoTwoPointGuides )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "a", { 0, 0 } ) );
    guides.Acquire( reference( "b", { 10000, 100 } ) );

    // On the line through both, which is all but horizontal
    const SNAP_SOURCE_CONTEXT         context = dragAt( { 20000, 200 } );
    const std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 300, 0, false, DIAGONALS_ON );

    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_GUIDE_COLLINEAR ), 0u );
    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_GUIDE_PERPENDICULAR ), 0u );
    BOOST_CHECK_EQUAL( countKind( candidates, SNAP_ID_KIND::SMART_GUIDE_Y ), 2u );
}


BOOST_AUTO_TEST_CASE( DiagonalGuideIsDrawnFromTheReferenceThroughTheMovingPoint )
{
    SNAP_SMART_GUIDES guides;
    guides.Acquire( reference( "pad", { 1000, 1000 } ) );

    const SNAP_SOURCE_CONTEXT         context = dragAt( { 5030, 5000 } );
    const std::vector<SNAP_CANDIDATE> candidates = guides.Collect( context, {}, 100, 0, false, DIAGONALS_ON );

    BOOST_REQUIRE_EQUAL( candidates.size(), 1u );
    BOOST_REQUIRE_EQUAL( candidates.front().guides.size(), 1u );

    const SNAP_GUIDE& guide = candidates.front().guides.front();

    BOOST_CHECK( guide.style == SNAP_GUIDE_STYLE::INFERENCE_LINE );
    BOOST_CHECK( guide.start == VECTOR2I( 1000, 1000 ) );
    BOOST_CHECK( guide.end == VECTOR2I( 5015, 5015 ) );
}


BOOST_AUTO_TEST_SUITE_END()
