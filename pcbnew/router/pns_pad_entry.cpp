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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "pns_pad_entry.h"

#include <algorithm>
#include <cmath>

#include <geometry/shape.h>
#include <math/util.h>
#include <trigo.h>

#include "pns_line.h"
#include "pns_node.h"
#include "pns_optimizer.h"
#include "pns_solid.h"

namespace PNS {

namespace PAD_ENTRY {

namespace {

// Corners a pad exit may not have: folding back on itself, or a zero-length leg
constexpr int FORBIDDEN_CORNERS = DIRECTION_45::ANG_ACUTE | DIRECTION_45::ANG_HALF_FULL
                                  | DIRECTION_45::ANG_UNDEFINED;


const SHAPE* padShape( const ITEM* aPad, int aLayer )
{
    if( !aPad || !aPad->OfKind( ITEM::SOLID_T ) )
        return nullptr;

    return aPad->Shape( aLayer );
}


bool insidePad( const ITEM* aPad, int aLayer, const VECTOR2I& aP )
{
    const SHAPE* shape = padShape( aPad, aLayer );

    return shape && shape->Collide( aP, 0 );
}


int forbiddenCorners( const SHAPE_LINE_CHAIN& aLine )
{
    int count = 0;

    for( int i = 0; i + 1 < aLine.SegmentCount(); i++ )
    {
        DIRECTION_45 a( aLine.CSegment( i ) );
        DIRECTION_45 b( aLine.CSegment( i + 1 ) );

        if( a.Angle( b ) & FORBIDDEN_CORNERS )
            count++;
    }

    return count;
}


// A vertex the new exit can join the line at: not in the middle of an arc
bool joinable( const SHAPE_LINE_CHAIN& aLine, int aIndex )
{
    if( aIndex == aLine.PointCount() - 1 )
        return true;

    return !aLine.IsPtOnArc( aIndex ) || aLine.IsArcStart( aIndex ) || aLine.IsArcEnd( aIndex );
}


// aDir scaled to aLength, exactly along the axis or the diagonal when aDir is one
VECTOR2I scaled( const VECTOR2D& aDir, double aLength )
{
    const double eps = 1e-9;

    if( std::abs( aDir.x ) < eps || std::abs( aDir.y ) < eps )
        return VECTOR2I( KiROUND( aDir.x * aLength ), KiROUND( aDir.y * aLength ) );

    if( std::abs( std::abs( aDir.x ) - std::abs( aDir.y ) ) < eps )
    {
        // Round the leg up so the diagonal still reaches aLength
        int leg = (int) std::ceil( aLength / M_SQRT2 );
        return VECTOR2I( aDir.x > 0 ? leg : -leg, aDir.y > 0 ? leg : -leg );
    }

    return VECTOR2I( KiROUND( aDir.x * aLength ), KiROUND( aDir.y * aLength ) );
}


struct CANDIDATE
{
    double           score;
    SHAPE_LINE_CHAIN prefix;   ///< the new exit: pad point, stub end, connection up to the join
    int              join;     ///< vertex of the original line the prefix ends on
};

} // anonymous namespace


bool AppliesTo( const ITEM* aItem, int aLayer )
{
    return aItem && aItem->OfKind( ITEM::SOLID_T ) && padShape( aItem, aLayer ) != nullptr;
}


std::array<VECTOR2D, 4> PadAxes( const ITEM* aPad )
{
    EDA_ANGLE orientation = ANGLE_0;

    if( aPad && aPad->OfKind( ITEM::SOLID_T ) )
        orientation = static_cast<const SOLID*>( aPad )->GetOrientation();

    orientation.Normalize();

    VECTOR2D u( 1.0, 0.0 );

    // Exact axes for the common rotations, so stubs stay on the grid
    double deg = orientation.AsDegrees();
    double nearest90 = std::round( deg / 90.0 ) * 90.0;

    if( std::abs( deg - nearest90 ) < 1e-6 )
    {
        int quadrant = ( (int) std::lround( nearest90 / 90.0 ) ) & 3;
        VECTOR2D base( 1.0, 0.0 );
        RotatePoint( base, EDA_ANGLE( quadrant * 90.0, DEGREES_T ) );
        u = VECTOR2D( std::round( base.x ), std::round( base.y ) );
    }
    else
    {
        RotatePoint( u, orientation );
    }

    VECTOR2D v( -u.y, u.x );

    return { u, v, -u, -v };
}


int DistanceToPadEdge( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom, const VECTOR2D& aDir )
{
    const SHAPE* shape = padShape( aPad, aLayer );

    if( !shape || !shape->Collide( aFrom, 0 ) )
        return 0;

    BOX2I  bbox = shape->BBox();
    double hi = (double) bbox.GetWidth() + bbox.GetHeight() + 2.0;
    double lo = 0.0;

    // Points from aFrom along aDir are inside the pad up to lo and outside from hi on
    while( hi - lo > 1.0 )
    {
        double   mid = ( lo + hi ) / 2.0;
        VECTOR2I p = aFrom + scaled( aDir, mid );

        if( shape->Collide( p, 0 ) )
            lo = mid;
        else
            hi = mid;
    }

    return (int) std::ceil( hi );
}


VECTOR2I StubEnd( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom, const VECTOR2D& aDir,
                  int aWidth )
{
    int edge = DistanceToPadEdge( aPad, aLayer, aFrom, aDir );

    return aFrom + scaled( aDir, (double) edge + std::max( aWidth, 1 ) );
}


std::vector<SHAPE_LINE_CHAIN> Breakouts( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom,
                                         int aWidth )
{
    std::vector<SHAPE_LINE_CHAIN> breakouts;

    for( const VECTOR2D& axis : PadAxes( aPad ) )
        breakouts.emplace_back( SHAPE_LINE_CHAIN( { aFrom, StubEnd( aPad, aLayer, aFrom, axis, aWidth ) } ) );

    return breakouts;
}


bool IsCleanExit( const SHAPE_LINE_CHAIN& aLine, const ITEM* aPad, int aLayer, int aWidth )
{
    if( aLine.SegmentCount() < 1 || aLine.IsArcSegment( 0 ) )
        return false;

    const SEG first = aLine.CSegment( 0 );
    const VECTOR2D d( first.B - first.A );
    const double   len = d.EuclideanNorm();

    if( len <= 0.0 )
        return false;

    const VECTOR2D t = d / len;

    for( const VECTOR2D& axis : PadAxes( aPad ) )
    {
        double dot = t.x * axis.x + t.y * axis.y;
        double cross = t.x * axis.y - t.y * axis.x;

        // Within a few hundredths of a degree, for rounding on the way
        if( dot <= 0.0 || std::abs( cross ) > 5e-4 )
            continue;

        // A lone straight segment is as clean as it gets
        if( aLine.SegmentCount() == 1 )
            return true;

        int edge = DistanceToPadEdge( aPad, aLayer, first.A, axis );

        if( len + 2.0 < (double) edge + aWidth / 2.0 )
            return false;

        DIRECTION_45 a( first );
        DIRECTION_45 b( aLine.CSegment( 1 ) );

        return !( a.Angle( b ) & FORBIDDEN_CORNERS );
    }

    return false;
}


RESULT FixExit( SHAPE_LINE_CHAIN& aLine, const ITEM* aPad, const LINE& aProto, NODE* aNode,
                bool aAllowColliding, DIRECTION_45::CORNER_MODE aCornerMode, int aMaxJoin )
{
    const int layer = aProto.Layer();
    const int width = aProto.Width();

    if( !AppliesTo( aPad, layer ) || aLine.PointCount() < 2 )
        return RESULT::NOT_A_PAD;

    const VECTOR2I a = aLine.CPoint( 0 );

    if( !insidePad( aPad, layer, a ) )
        return RESULT::NOT_A_PAD;

    if( IsCleanExit( aLine, aPad, layer, width ) )
        return RESULT::ALREADY_CLEAN;

    const int n = aLine.PointCount();
    const int maxJoin = std::min( aMaxJoin, n - 1 );

    // Length of the original line from each vertex to its end
    std::vector<double> restLength( n, 0.0 );

    for( int i = n - 2; i >= 0; i-- )
        restLength[i] = restLength[i + 1] + aLine.CSegment( i ).Length();

    std::vector<CANDIDATE> candidates;
    const DIRECTION_45     undefined;

    for( const VECTOR2D& axis : PadAxes( aPad ) )
    {
        const VECTOR2I stubEnd = StubEnd( aPad, layer, a, axis, width );

        for( int k = 1; k <= maxJoin; k++ )
        {
            if( !joinable( aLine, k ) )
                continue;

            const VECTOR2I pk = aLine.CPoint( k );

            // Joining inside the pad would leave the stub hanging out of it
            if( insidePad( aPad, layer, pk ) )
                continue;

            std::vector<SHAPE_LINE_CHAIN> connections;

            if( pk == stubEnd )
            {
                connections.emplace_back( SHAPE_LINE_CHAIN( { stubEnd } ) );
            }
            else
            {
                for( bool diag : { false, true } )
                    connections.push_back( undefined.BuildInitialTrace( stubEnd, pk, diag, aCornerMode ) );

                // A dog-leg through the midpoint, for the cases where two legs cannot line up
                // with both the stub and the rest of the line
                const VECTOR2I mid = ( stubEnd + pk ) / 2;

                for( bool diag1 : { false, true } )
                {
                    for( bool diag2 : { false, true } )
                    {
                        SHAPE_LINE_CHAIN c = undefined.BuildInitialTrace( stubEnd, mid, diag1, aCornerMode );
                        c.Append( undefined.BuildInitialTrace( mid, pk, diag2, aCornerMode ) );
                        connections.push_back( std::move( c ) );
                    }
                }
            }

            for( SHAPE_LINE_CHAIN& connection : connections )
            {
                SHAPE_LINE_CHAIN prefix( { a, stubEnd } );
                prefix.Append( connection );
                prefix.Simplify();

                if( prefix.SegmentCount() < 1 || prefix.CLastPoint() != pk )
                    continue;

                // The exit itself plus the segment it joins onto must not fold back anywhere
                SHAPE_LINE_CHAIN local( prefix );

                if( k + 1 < n )
                    local.Append( aLine.CPoint( k + 1 ) );

                if( forbiddenCorners( local ) )
                    continue;

                if( !IsCleanExit( local, aPad, layer, width ) )
                    continue;

                double score = prefix.Length() + restLength[k]
                               + COST_ESTIMATOR::CornerCost( local ) * std::max( width, 1 ) / 5.0;

                candidates.push_back( { score, std::move( prefix ), k } );
            }
        }
    }

    if( candidates.empty() )
        return RESULT::NOT_POSSIBLE;

    std::stable_sort( candidates.begin(), candidates.end(),
                      []( const CANDIDATE& aA, const CANDIDATE& aB )
                      {
                          return aA.score < aB.score;
                      } );

    const CANDIDATE* picked = nullptr;

    if( !aNode )
    {
        picked = &candidates.front();
    }
    else
    {
        for( const CANDIDATE& c : candidates )
        {
            LINE probe( aProto, c.prefix );

            if( !aNode->CheckColliding( &probe ) )
            {
                picked = &c;
                break;
            }
        }

        if( !picked && aAllowColliding )
            picked = &candidates.front();
    }

    if( !picked )
        return RESULT::NOT_POSSIBLE;

    SHAPE_LINE_CHAIN result( picked->prefix );

    if( picked->join < n - 1 )
        result.Append( aLine.Slice( picked->join, -1 ) );

    aLine = std::move( result );

    return RESULT::FIXED;
}


bool Enforce( LINE& aLine, const ITEM* aStartPad, const ITEM* aEndPad, NODE* aNode,
              bool aAllowColliding, DIRECTION_45::CORNER_MODE aCornerMode )
{
    if( aLine.PointCount() < 2 )
        return false;

    const int layer = aLine.Layer();
    bool      changed = false;
    bool      startClean = false;

    SHAPE_LINE_CHAIN shape( aLine.CLine() );

    if( aStartPad && AppliesTo( aStartPad, layer ) )
    {
        RESULT r = FixExit( shape, aStartPad, aLine, aNode, aAllowColliding, aCornerMode );

        changed |= ( r == RESULT::FIXED );
        startClean = ( r == RESULT::FIXED || r == RESULT::ALREADY_CLEAN );
    }

    // A pad the line starts and ends in (a loop back into the same pad) has no entry to fix
    if( aEndPad && aEndPad != aStartPad && AppliesTo( aEndPad, layer ) )
    {
        SHAPE_LINE_CHAIN reversed = shape.Reverse();

        // Keep clear of the clean exit at the start: join no further back than its stub end
        int maxJoin = startClean ? std::min( 3, reversed.PointCount() - 2 ) : 3;

        if( maxJoin >= 1 )
        {
            RESULT r = FixExit( reversed, aEndPad, aLine, aNode, aAllowColliding, aCornerMode,
                                maxJoin );

            if( r == RESULT::FIXED )
            {
                shape = reversed.Reverse();
                changed = true;
            }
        }
    }

    if( changed )
        aLine.SetShape( shape );

    return changed;
}

} // namespace PAD_ENTRY

} // namespace PNS
