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

#include <snap/smart_guides.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <tuple>


namespace
{
// Guides must outrank ordinary bounding-box alignment, which shares their tier and subtype: the
// user picked these references on purpose.
constexpr int SMART_GUIDE_AFFINITY = -1;

int clampCoordinate( int64_t aValue )
{
    return static_cast<int>( std::clamp<int64_t>( aValue, std::numeric_limits<int>::min(),
                                                  std::numeric_limits<int>::max() ) );
}

/// One guide target: a coordinate pair to align with, and how to name and draw it.
struct TARGET
{
    SNAP_STABLE_ID          id;
    VECTOR2I                position;
    bool                    midpoint;
    std::optional<SNAP_GUIDE> span;
};
} // namespace


void SNAP_SMART_GUIDES::SetCapacity( size_t aCapacity )
{
    m_capacity = aCapacity;

    if( m_references.size() > m_capacity )
        m_references.resize( m_capacity );
}


bool SNAP_SMART_GUIDES::Acquire( const SNAP_SMART_GUIDE_REFERENCE& aReference )
{
    if( m_capacity == 0 )
        return false;

    auto held = std::find_if( m_references.begin(), m_references.end(),
                              [&]( const SNAP_SMART_GUIDE_REFERENCE& aHeld )
                              {
                                  return aHeld.id == aReference.id;
                              } );

    if( held != m_references.end() )
    {
        const bool changed = held != m_references.begin() || held->position != aReference.position;

        m_references.erase( held );
        m_references.insert( m_references.begin(), aReference );
        return changed;
    }

    m_references.insert( m_references.begin(), aReference );

    if( m_references.size() > m_capacity )
        m_references.resize( m_capacity );

    return true;
}


bool SNAP_SMART_GUIDES::Brush( const VECTOR2I& aCursor, const std::vector<SNAP_SMART_GUIDE_REFERENCE>& aNearby,
                               int aCaptureRadius, CLOCK::time_point aNow )
{
    const SNAP_SMART_GUIDE_REFERENCE* nearest = nullptr;
    int64_t                           nearestDistance = 0;
    const int64_t                     limit = static_cast<int64_t>( aCaptureRadius ) * aCaptureRadius;

    for( const SNAP_SMART_GUIDE_REFERENCE& reference : aNearby )
    {
        const int64_t distance = reference.position.SquaredDistance( aCursor );

        if( distance > limit )
            continue;

        // The id breaks ties so coincident points do not swap places from frame to frame
        if( !nearest || std::tie( distance, reference.id ) < std::tie( nearestDistance, nearest->id ) )
        {
            nearest = &reference;
            nearestDistance = distance;
        }
    }

    if( !nearest )
    {
        m_pending.reset();
        return false;
    }

    const bool held = std::any_of( m_references.begin(), m_references.end(),
                                   [&]( const SNAP_SMART_GUIDE_REFERENCE& aHeld )
                                   {
                                       return aHeld.id == nearest->id;
                                   } );

    if( !held && m_dwell > CLOCK::duration::zero() )
    {
        if( !m_pending || m_pending->id != nearest->id )
        {
            m_pending = PENDING{ nearest->id, aNow };
            return false;
        }

        if( aNow - m_pending->since < m_dwell )
            return false;
    }

    m_pending.reset();
    return Acquire( *nearest );
}


void SNAP_SMART_GUIDES::Clear()
{
    m_references.clear();
    m_pending.reset();
}


VECTOR2I SNAP_SMART_GUIDES::Midpoint( const VECTOR2I& aFirst, const VECTOR2I& aSecond )
{
    return VECTOR2I( static_cast<int>( ( static_cast<int64_t>( aFirst.x ) + aSecond.x ) / 2 ),
                     static_cast<int>( ( static_cast<int64_t>( aFirst.y ) + aSecond.y ) / 2 ) );
}


bool SNAP_SMART_GUIDES::IsSmartGuide( const SNAP_STABLE_ID& aId )
{
    switch( aId.kind )
    {
    case SNAP_ID_KIND::SMART_GUIDE_X:
    case SNAP_ID_KIND::SMART_GUIDE_Y:
    case SNAP_ID_KIND::SMART_MIDPOINT_X:
    case SNAP_ID_KIND::SMART_MIDPOINT_Y: return true;
    default:                             return false;
    }
}


std::vector<SNAP_CANDIDATE> SNAP_SMART_GUIDES::Collect( const SNAP_SOURCE_CONTEXT& aContext,
                                                        const std::vector<VECTOR2I>& aMovingPoints, int aRadius,
                                                        int aOvershoot, bool aMidpoints ) const
{
    std::vector<SNAP_CANDIDATE> result;

    if( m_references.empty() || aRadius < 0 )
        return result;

    std::vector<VECTOR2I> movingPoints = aMovingPoints;

    if( movingPoints.empty() )
        movingPoints.push_back( aContext.sourcePoint );

    // Two features at the same place would offer every guide twice
    std::vector<VECTOR2I> uniquePoints;

    for( const VECTOR2I& point : movingPoints )
    {
        if( std::find( uniquePoints.begin(), uniquePoints.end(), point ) == uniquePoints.end() )
            uniquePoints.push_back( point );
    }

    std::vector<TARGET> targets;

    for( const SNAP_SMART_GUIDE_REFERENCE& reference : m_references )
    {
        if( aContext.movingItem && aContext.movingItem->target == reference.id.target )
            continue;

        targets.push_back( { reference.id, reference.position, false, std::nullopt } );
    }

    if( aMidpoints )
    {
        const size_t direct = targets.size();

        for( size_t first = 0; first < direct; ++first )
        {
            for( size_t second = first + 1; second < direct; ++second )
            {
                const VECTOR2I& a = targets[first].position;
                const VECTOR2I& b = targets[second].position;

                if( a == b )
                    continue;

                targets.push_back( { MakeIntersectionSnapId( targets[first].id, targets[second].id, 0 ),
                                     Midpoint( a, b ), true,
                                     SNAP_GUIDE{ a, b, SNAP_GUIDE_STYLE::INFERENCE_SPAN } } );
            }
        }
    }

    const double divisor = std::max( 1, aRadius );

    for( const TARGET& target : targets )
    {
        for( size_t feature = 0; feature < uniquePoints.size(); ++feature )
        {
            const VECTOR2I& moving = uniquePoints[feature];

            for( bool vertical : { true, false } )
            {
                // A vertical guide fixes x, a horizontal one fixes y
                const int targetCoordinate = vertical ? target.position.x : target.position.y;
                const int movingCoordinate = vertical ? moving.x : moving.y;
                const int sourceCoordinate = vertical ? aContext.sourcePoint.x : aContext.sourcePoint.y;

                const int64_t displacement = static_cast<int64_t>( targetCoordinate ) - movingCoordinate;

                if( std::abs( displacement ) > aRadius )
                    continue;

                const int64_t resolved = static_cast<int64_t>( sourceCoordinate ) + displacement;

                if( resolved < std::numeric_limits<int>::min() || resolved > std::numeric_limits<int>::max() )
                    continue;

                SNAP_ID_KIND kind;

                if( target.midpoint )
                    kind = vertical ? SNAP_ID_KIND::SMART_MIDPOINT_X : SNAP_ID_KIND::SMART_MIDPOINT_Y;
                else
                    kind = vertical ? SNAP_ID_KIND::SMART_GUIDE_X : SNAP_ID_KIND::SMART_GUIDE_Y;

                SNAP_STABLE_ID id = MakeDerivedSnapId( kind, target.id, static_cast<int>( feature ) );
                const double   residual = std::abs( displacement ) / divisor;

                SNAP_CANDIDATE candidate =
                        vertical ? SNAP_CANDIDATE::AxisX( std::move( id ), SNAP_PRIORITY_TIER::OBJECT,
                                                          SNAP_CANDIDATE_SUBTYPE::BBOX_LAYOUT,
                                                          static_cast<int>( resolved ), residual )
                                 : SNAP_CANDIDATE::AxisY( std::move( id ), SNAP_PRIORITY_TIER::OBJECT,
                                                          SNAP_CANDIDATE_SUBTYPE::BBOX_LAYOUT,
                                                          static_cast<int>( resolved ), residual );
                candidate.referenceAffinity = SMART_GUIDE_AFFINITY;

                // The guide runs along the fixed coordinate, from the reference to the moving point
                const int referenceAlong = vertical ? target.position.y : target.position.x;
                const int movingAlong = vertical ? moving.y : moving.x;
                const int low = clampCoordinate( static_cast<int64_t>( std::min( referenceAlong, movingAlong ) )
                                                 - aOvershoot );
                const int high = clampCoordinate( static_cast<int64_t>( std::max( referenceAlong, movingAlong ) )
                                                  + aOvershoot );

                if( vertical )
                {
                    candidate.guides.push_back( { VECTOR2I( targetCoordinate, low ),
                                                  VECTOR2I( targetCoordinate, high ),
                                                  SNAP_GUIDE_STYLE::INFERENCE_LINE } );
                }
                else
                {
                    candidate.guides.push_back( { VECTOR2I( low, targetCoordinate ),
                                                  VECTOR2I( high, targetCoordinate ),
                                                  SNAP_GUIDE_STYLE::INFERENCE_LINE } );
                }

                if( target.span )
                    candidate.guides.push_back( *target.span );

                result.push_back( std::move( candidate ) );
            }
        }
    }

    return result;
}
