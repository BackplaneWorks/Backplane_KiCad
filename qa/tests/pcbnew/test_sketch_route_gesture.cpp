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

#include <router/sketch_route_gesture.h>

using SKETCH_GESTURE::RATLINE;


BOOST_AUTO_TEST_SUITE( SketchRouteGesture )


/// Eight ratsnest lines of a bus, side by side, running left to right
static std::vector<RATLINE> busLines()
{
    std::vector<RATLINE> lines;

    for( int i = 0; i < 8; i++ )
    {
        RATLINE line;
        line.m_a = VECTOR2I( 0, i * 1000 );
        line.m_b = VECTOR2I( 20000, i * 1000 );
        line.m_radiusA = 300;
        line.m_radiusB = 300;
        lines.push_back( line );
    }

    return lines;
}


BOOST_AUTO_TEST_CASE( SweepAcrossRatsnestPicksInStrokeOrder )
{
    const std::vector<RATLINE> lines = busLines();

    // Down across lines 2..5, mid-way along them
    std::vector<int> picked = SKETCH_GESTURE::Sweep( { { 10000, 1500 }, { 10000, 5500 } }, lines, 100 );

    const std::vector<int> forward = { 2, 3, 4, 5 };
    BOOST_CHECK_EQUAL_COLLECTIONS( picked.begin(), picked.end(), forward.begin(), forward.end() );

    // The same stroke the other way picks the same lines in the other order
    picked = SKETCH_GESTURE::Sweep( { { 10000, 5500 }, { 10000, 1500 } }, lines, 100 );

    const std::vector<int> reversed = { 5, 4, 3, 2 };
    BOOST_CHECK_EQUAL_COLLECTIONS( picked.begin(), picked.end(), reversed.begin(), reversed.end() );
}


BOOST_AUTO_TEST_CASE( SweepOverPadsPicksThem )
{
    const std::vector<RATLINE> lines = busLines();

    // Down the left pad column, just beside the anchors and not crossing any line: the pads
    // are touched through their size and the brush
    std::vector<int> picked = SKETCH_GESTURE::Sweep( { { -350, -200 }, { -350, 3200 } }, lines, 100 );

    const std::vector<int> expected = { 0, 1, 2, 3 };
    BOOST_CHECK_EQUAL_COLLECTIONS( picked.begin(), picked.end(), expected.begin(), expected.end() );

    // Too far from the pads to touch, and still not crossing
    BOOST_CHECK( SKETCH_GESTURE::Sweep( { { -900, -200 }, { -900, 3200 } }, lines, 100 ).empty() );
}


BOOST_AUTO_TEST_CASE( StrokeAlongsideDoesNotPick )
{
    const std::vector<RATLINE> lines = busLines();

    // Between two lines, parallel to them and clear of the pads at either end: a guide drawn
    // through a bus must not grab it
    BOOST_CHECK( SKETCH_GESTURE::Sweep( { { 2000, 2500 }, { 18000, 2500 } }, lines, 100 ).empty() );
}


BOOST_AUTO_TEST_CASE( ClickPicksPadOrLine )
{
    const std::vector<RATLINE> lines = busLines();

    BOOST_CHECK( SKETCH_GESTURE::Hits( { { 20100, 3050 } }, lines[3], 100 ) );     // on a pad
    BOOST_CHECK( SKETCH_GESTURE::Hits( { { 9000, 4000 } }, lines[4], 100 ) );      // on a line
    BOOST_CHECK( !SKETCH_GESTURE::Hits( { { 9000, 4500 } }, lines[4], 100 ) );     // between lines
    BOOST_CHECK( !SKETCH_GESTURE::Hits( {}, lines[4], 100 ) );                     // no stroke
}


BOOST_AUTO_TEST_CASE( MultiSegmentStrokeOrdersAcrossSegments )
{
    std::vector<RATLINE> lines( 2 );

    lines[0].m_a = VECTOR2I( 5000, -1000 );
    lines[0].m_b = VECTOR2I( 5000, 1000 );
    lines[1].m_a = VECTOR2I( 1000, 4000 );
    lines[1].m_b = VECTOR2I( 1000, 6000 );

    // An L: first leg crosses line 0 late, second leg crosses line 1
    std::vector<int> picked = SKETCH_GESTURE::Sweep( { { 0, 0 }, { 8000, 0 }, { 8000, 5000 }, { 0, 5000 } },
                                                     lines, 50 );

    const std::vector<int> expected = { 0, 1 };
    BOOST_CHECK_EQUAL_COLLECTIONS( picked.begin(), picked.end(), expected.begin(), expected.end() );
}


BOOST_AUTO_TEST_CASE( SimplifyKeepsCornersDropsNoise )
{
    // A freehand L with a wobble of 30 on each leg
    std::vector<VECTOR2I> stroke;

    for( int x = 0; x <= 10000; x += 500 )
        stroke.emplace_back( x, ( x / 500 ) % 2 ? 30 : -30 );

    for( int y = 500; y <= 10000; y += 500 )
        stroke.emplace_back( 10000 + ( ( y / 500 ) % 2 ? 30 : -30 ), y );

    const SHAPE_LINE_CHAIN guide = SKETCH_GESTURE::Simplify( stroke, 100 );

    BOOST_REQUIRE_EQUAL( guide.PointCount(), 3 );
    BOOST_CHECK( guide.CPoint( 0 ) == stroke.front() );
    BOOST_CHECK( guide.CPoint( 2 ) == stroke.back() );
    BOOST_CHECK_LT( ( guide.CPoint( 1 ) - VECTOR2I( 10000, 0 ) ).EuclideanNorm(), 600 );

    // No point of the stroke is further from the guide than the tolerance
    for( const VECTOR2I& pt : stroke )
        BOOST_CHECK_LE( guide.Distance( pt ), 100 );
}


BOOST_AUTO_TEST_CASE( SimplifyDegenerateStrokes )
{
    BOOST_CHECK_EQUAL( SKETCH_GESTURE::Simplify( {}, 100 ).PointCount(), 0 );
    BOOST_CHECK_EQUAL( SKETCH_GESTURE::Simplify( { { 5, 5 } }, 100 ).PointCount(), 1 );

    // Repeats collapse; a stroke that never left its start is one point
    BOOST_CHECK_EQUAL( SKETCH_GESTURE::Simplify( { { 5, 5 }, { 5, 5 }, { 5, 5 } }, 100 ).PointCount(), 1 );

    // A closed loop keeps its far side rather than collapsing onto its (zero length) chord
    const SHAPE_LINE_CHAIN loop =
            SKETCH_GESTURE::Simplify( { { 0, 0 }, { 5000, 0 }, { 5000, 5000 }, { 0, 5000 }, { 0, 10 } }, 100 );

    BOOST_CHECK_GE( loop.PointCount(), 4 );

    // Without a tolerance the points are kept as drawn
    BOOST_CHECK_EQUAL( SKETCH_GESTURE::Simplify( { { 0, 0 }, { 10, 1 }, { 20, 0 } }, 0 ).PointCount(), 3 );
}


BOOST_AUTO_TEST_CASE( RibbonIsAsWideAsTheBundle )
{
    const int width = 200000;       // 0.2 mm track
    const int clearance = 200000;   // 0.2 mm clearance

    auto full =
            [&]( int aCount )
            {
                return 2 * SKETCH_GESTURE::RibbonHalfWidth( std::vector<int>( aCount, width ),
                                                            std::vector<int>( aCount, clearance ) );
            };

    // The tracks, the gaps between them and half a clearance outside: no wider than that
    BOOST_CHECK_EQUAL( full( 1 ), 400000 );
    BOOST_CHECK_EQUAL( full( 4 ), 4 * width + 3 * clearance + clearance );
    BOOST_CHECK_EQUAL( full( 8 ), 8 * width + 7 * clearance + clearance );

    // Classes of different sizes add up as they are, the larger clearance between neighbours
    BOOST_CHECK_EQUAL( 2 * SKETCH_GESTURE::RibbonHalfWidth( { 200000, 1000000 }, { 200000, 300000 } ),
                       200000 + 300000 + 1000000 + 300000 );

    BOOST_CHECK_EQUAL( SKETCH_GESTURE::RibbonHalfWidth( {}, {} ), 0 );
    BOOST_CHECK_EQUAL( SKETCH_GESTURE::RibbonHalfWidth( { 200000 }, {} ), 0 );
}


BOOST_AUTO_TEST_SUITE_END()
