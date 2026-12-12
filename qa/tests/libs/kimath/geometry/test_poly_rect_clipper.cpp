/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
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

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <random>

#include <geometry/poly_rect_clipper.h>
#include <geometry/shape_poly_set.h>


namespace
{
/// The tiles are this wide and high, and the shapes only have corners on a finer grid of 10
const int TILE = 100;


SHAPE_POLY_SET box( int aLeft, int aTop, int aRight, int aBottom )
{
    SHAPE_POLY_SET poly;

    poly.NewOutline();
    poly.Append( aLeft, aTop );
    poly.Append( aRight, aTop );
    poly.Append( aRight, aBottom );
    poly.Append( aLeft, aBottom );
    return poly;
}


/// A square on its corner, which crosses the borders of the tiles at whole coordinates
SHAPE_POLY_SET diamond( int aX, int aY, int aRadius )
{
    SHAPE_POLY_SET poly;

    poly.NewOutline();
    poly.Append( aX - aRadius, aY );
    poly.Append( aX, aY - aRadius );
    poly.Append( aX + aRadius, aY );
    poly.Append( aX, aY + aRadius );
    return poly;
}


/**
 * @return true if every edge runs along an axis or a diagonal between points on a grid of 5,
 *         so that it crosses the borders of the tiles at whole coordinates.
 */
bool isExact( const SHAPE_POLY_SET& aPolys )
{
    for( auto it = aPolys.CIterateSegmentsWithHoles(); it; it++ )
    {
        SEG      seg = *it;
        VECTOR2I delta = seg.B - seg.A;

        if( seg.A.x % 5 || seg.A.y % 5 )
            return false;

        if( delta.x != 0 && delta.y != 0 && std::abs( delta.x ) != std::abs( delta.y ) )
            return false;
    }

    return true;
}


/**
 * @return how many pairs of edges lie on top of each other for some length, which is what
 *         two outlines that should have been merged look like.
 */
int countSharedEdges( const SHAPE_POLY_SET& aPolys )
{
    std::vector<SEG> segs;

    for( auto it = aPolys.CIterateSegmentsWithHoles(); it; it++ )
        segs.push_back( *it );

    int shared = 0;

    for( size_t ii = 0; ii < segs.size(); ++ii )
    {
        for( size_t jj = ii + 1; jj < segs.size(); ++jj )
        {
            const SEG& a = segs[ii];
            const SEG& b = segs[jj];
            VECTOR2L   dir = VECTOR2L( a.B ) - VECTOR2L( a.A );

            if( dir.Cross( VECTOR2L( b.A ) - VECTOR2L( a.A ) ) != 0
                    || dir.Cross( VECTOR2L( b.B ) - VECTOR2L( a.A ) ) != 0 )
            {
                continue;
            }

            int64_t from = dir.Dot( VECTOR2L( b.A ) - VECTOR2L( a.A ) );
            int64_t to = dir.Dot( VECTOR2L( b.B ) - VECTOR2L( a.A ) );

            if( std::min( std::max( from, to ), dir.Dot( dir ) ) > std::max<int64_t>( std::min( from, to ), 0 ) )
                shared++;
        }
    }

    return shared;
}


/**
 * Cuts a polygon set into tiles and puts it back together, which has to give what it was.
 *
 * @return false if the polygon set can't be cut without rounding, and was left alone.
 */
bool checkRoundTrip( const SHAPE_POLY_SET& aPolys, int aColumns, int aRows, const std::string& aName )
{
    SHAPE_POLY_SET whole = aPolys;

    whole.Simplify();

    if( !isExact( whole ) )
        return false;

    POLY_RECT_CLIPPER           clipper( whole );
    std::vector<SHAPE_POLY_SET> parts;
    std::vector<BOX2I>          rects;
    double                      area = 0.0;

    for( int row = 0; row < aRows; ++row )
    {
        for( int column = 0; column < aColumns; ++column )
        {
            rects.emplace_back( VECTOR2I( column * TILE, row * TILE ), VECTOR2I( TILE, TILE ) );
            parts.push_back( clipper.Clip( rects.back() ) );
            area += parts.back().Area();
        }
    }

    SHAPE_POLY_SET stitched = POLY_RECT_CLIPPER::Stitch( parts, rects );

    BOOST_TEST_CONTEXT( aName )
    {
        // Taking away a stretch of border that runs both ways doesn't change the area, which
        // rings that overlap or that are there twice would add to
        BOOST_CHECK_EQUAL( stitched.Area(), area );

        // Nothing still ends at a border that has copper on its other side
        BOOST_CHECK_EQUAL( countSharedEdges( stitched ), 0 );

        // The same copper, going by points that no edge can pass through
        int differences = 0;

        for( int x = 2; x < aColumns * TILE; x += 5 )
        {
            for( int y = 1; y < aRows * TILE; y += 5 )
            {
                if( stitched.Contains( VECTOR2I( x, y ) ) != whole.Contains( VECTOR2I( x, y ) ) )
                    differences++;
            }
        }

        BOOST_CHECK_EQUAL( differences, 0 );
    }

    return true;
}
} // namespace


BOOST_AUTO_TEST_SUITE( PolyRectClipper )


BOOST_AUTO_TEST_CASE( StitchWholeTiles )
{
    checkRoundTrip( box( 0, 0, 3 * TILE, 2 * TILE ), 3, 2, "all tiles full" );
    checkRoundTrip( box( 10, 10, 3 * TILE - 10, 2 * TILE - 10 ), 3, 2, "inset" );
    checkRoundTrip( box( 0, 0, TILE, TILE ), 3, 2, "one tile" );
}


BOOST_AUTO_TEST_CASE( StitchTouchingAtCorner )
{
    // Two tiles that only share a corner stay two outlines
    SHAPE_POLY_SET polys = box( 0, 0, TILE, TILE );

    polys.Append( box( TILE, TILE, 2 * TILE, 2 * TILE ) );
    checkRoundTrip( polys, 2, 2, "diagonal tiles" );

    // Three tiles around a corner are one outline with a notch
    polys.Append( box( TILE, 0, 2 * TILE, TILE ) );
    checkRoundTrip( polys, 2, 2, "three tiles" );

    // Diamonds that meet in a point on a border, and in the corner of four tiles
    SHAPE_POLY_SET diamonds = diamond( 50, 100, 30 );

    diamonds.Append( diamond( 110, 100, 30 ) );
    diamonds.Append( diamond( 100, 160, 30 ) );
    checkRoundTrip( diamonds, 2, 2, "diamonds" );
}


BOOST_AUTO_TEST_CASE( StitchHolesAcrossBorders )
{
    // A frame around the corner of four tiles: its hole only closes when they are stitched
    SHAPE_POLY_SET frame = box( 20, 20, 180, 180 );

    frame.BooleanSubtract( box( 60, 60, 140, 140 ) );
    checkRoundTrip( frame, 2, 2, "frame" );

    // An island in that hole, with a hole of its own inside one tile
    SHAPE_POLY_SET island = box( 70, 70, 130, 130 );

    island.BooleanSubtract( box( 110, 110, 120, 120 ) );
    frame.Append( island );
    checkRoundTrip( frame, 2, 2, "frame with island" );

    // A hole that touches a border from one side, and one that lies along it
    SHAPE_POLY_SET plane = box( 0, 0, 3 * TILE, 3 * TILE );

    plane.BooleanSubtract( diamond( 70, 150, 30 ) );
    plane.BooleanSubtract( box( 200, 120, 230, 180 ) );
    plane.BooleanSubtract( box( 120, 200, 180, 240 ) );
    checkRoundTrip( plane, 3, 3, "holes on borders" );
}


BOOST_AUTO_TEST_CASE( StitchRandom )
{
    std::mt19937 rng( 20261212 );

    auto pick =
            [&]( int aFrom, int aTo )
            {
                return 10 * std::uniform_int_distribution<int>( aFrom, aTo )( rng );
            };

    int checked = 0;

    for( int run = 0; run < 1000; ++run )
    {
        const int columns = 2 + run % 3;
        const int rows = 2 + ( run / 3 ) % 3;
        const int width = columns * TILE / 10;
        const int height = rows * TILE / 10;

        SHAPE_POLY_SET polys;
        SHAPE_POLY_SET holes;

        for( int ii = 0; ii < 12; ++ii )
        {
            SHAPE_POLY_SET shape;

            if( ii % 2 )
            {
                int w = pick( 1, 12 );
                int h = pick( 1, 12 );
                int x = pick( 0, width - w / 10 );
                int y = pick( 0, height - h / 10 );

                shape = box( x, y, x + w, y + h );
            }
            else
            {
                int r = pick( 1, 8 );

                shape = diamond( pick( r / 10, width - r / 10 ), pick( r / 10, height - r / 10 ), r );
            }

            if( ii % 4 == 3 )
                holes.Append( shape );
            else
                polys.Append( shape );
        }

        polys.Simplify();
        polys.BooleanSubtract( holes );

        if( checkRoundTrip( polys, columns, rows, "random " + std::to_string( run ) ) )
            checked++;
    }

    BOOST_CHECK_GT( checked, 900 );
}


BOOST_AUTO_TEST_SUITE_END()
