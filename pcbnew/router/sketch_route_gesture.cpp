/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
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


#include "sketch_route_gesture.h"

#include <algorithm>
#include <limits>
#include <utility>

#include <geometry/seg.h>


namespace SKETCH_GESTURE
{

/// How far along the stroke (in segments, then by distance on the segment) it first picks the
/// line; negative when it does not
static double firstHit( const std::vector<VECTOR2I>& aStroke, const RATLINE& aLine, int aBrush )
{
    if( aStroke.empty() )
        return -1.0;

    const SEG line( aLine.m_a, aLine.m_b );
    const int reachA = aBrush + aLine.m_radiusA;
    const int reachB = aBrush + aLine.m_radiusB;

    auto touches =
            [&]( const SEG& aSeg )
            {
                return aSeg.Distance( aLine.m_a ) <= reachA || aSeg.Distance( aLine.m_b ) <= reachB
                       || aSeg.Distance( line ) == 0;
            };

    if( aStroke.size() == 1 )
        return touches( SEG( aStroke[0], aStroke[0] ) ) ? 0.0 : -1.0;

    for( size_t i = 0; i + 1 < aStroke.size(); i++ )
    {
        const SEG seg( aStroke[i], aStroke[i + 1] );

        if( !touches( seg ) )
            continue;

        // Where on this segment: the nearest of what it touches, seen from the segment's start
        double best = std::numeric_limits<double>::max();

        if( seg.Distance( aLine.m_a ) <= reachA )
            best = std::min<double>( best, ( seg.NearestPoint( aLine.m_a ) - seg.A ).EuclideanNorm() );

        if( seg.Distance( aLine.m_b ) <= reachB )
            best = std::min<double>( best, ( seg.NearestPoint( aLine.m_b ) - seg.A ).EuclideanNorm() );

        if( seg.Distance( line ) == 0 )
            best = std::min<double>( best, ( seg.NearestPoint( line ) - seg.A ).EuclideanNorm() );

        const double length = std::max<double>( 1.0, ( seg.B - seg.A ).EuclideanNorm() );

        return double( i ) + std::min( best / length, 1.0 );
    }

    return -1.0;
}


bool Hits( const std::vector<VECTOR2I>& aStroke, const RATLINE& aLine, int aBrush )
{
    return firstHit( aStroke, aLine, aBrush ) >= 0.0;
}


std::vector<int> Sweep( const std::vector<VECTOR2I>& aStroke, const std::vector<RATLINE>& aLines,
                        int aBrush )
{
    std::vector<std::pair<double, int>> hits;

    for( size_t i = 0; i < aLines.size(); i++ )
    {
        const double at = firstHit( aStroke, aLines[i], aBrush );

        if( at >= 0.0 )
            hits.emplace_back( at, int( i ) );
    }

    std::stable_sort( hits.begin(), hits.end(),
                      []( const auto& aLhs, const auto& aRhs )
                      {
                          return aLhs.first < aRhs.first;
                      } );

    std::vector<int> picked;
    picked.reserve( hits.size() );

    for( const auto& [at, index] : hits )
        picked.push_back( index );

    return picked;
}


SHAPE_LINE_CHAIN Simplify( const std::vector<VECTOR2I>& aPoints, int aTolerance )
{
    std::vector<VECTOR2I> pts;

    for( const VECTOR2I& pt : aPoints )
    {
        if( pts.empty() || pts.back() != pt )
            pts.push_back( pt );
    }

    SHAPE_LINE_CHAIN result;

    if( pts.size() < 3 || aTolerance <= 0 )
    {
        for( const VECTOR2I& pt : pts )
            result.Append( pt );

        return result;
    }

    std::vector<bool>                   keep( pts.size(), false );
    std::vector<std::pair<int, int>>    spans;

    keep.front() = true;
    keep.back() = true;
    spans.emplace_back( 0, int( pts.size() ) - 1 );

    while( !spans.empty() )
    {
        const auto [first, last] = spans.back();
        spans.pop_back();

        if( last - first < 2 )
            continue;

        const SEG chord( pts[first], pts[last] );
        int       farthest = -1;
        int       farthestDist = aTolerance;

        for( int i = first + 1; i < last; i++ )
        {
            const int dist = chord.Distance( pts[i] );

            if( dist > farthestDist )
            {
                farthestDist = dist;
                farthest = i;
            }
        }

        if( farthest < 0 )
            continue;

        keep[farthest] = true;
        spans.emplace_back( first, farthest );
        spans.emplace_back( farthest, last );
    }

    for( size_t i = 0; i < pts.size(); i++ )
    {
        if( keep[i] )
            result.Append( pts[i] );
    }

    return result;
}


int RibbonHalfWidth( const std::vector<int>& aWidths, const std::vector<int>& aClearances )
{
    if( aWidths.empty() || aWidths.size() != aClearances.size() )
        return 0;

    int64_t total = 0;
    int     margin = 0;

    for( size_t i = 0; i < aWidths.size(); i++ )
    {
        total += std::max( 0, aWidths[i] );
        margin = std::max( margin, aClearances[i] );

        // Neighbours keep the larger of their two clearances apart
        if( i + 1 < aWidths.size() )
            total += std::max( 0, std::max( aClearances[i], aClearances[i + 1] ) );
    }

    // Half a clearance each side, which is what the bundle keeps free of other copper's share
    total += std::max( 0, margin );

    return (int) std::min<int64_t>( ( total + 1 ) / 2, std::numeric_limits<int>::max() );
}

} // namespace SKETCH_GESTURE
