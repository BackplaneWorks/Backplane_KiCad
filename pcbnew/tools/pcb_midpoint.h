// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <math/vector2d.h>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace PCB_MIDPOINT
{
enum class AXIS
{
    X,
    Y,
    XY
};

// Round half-IU ties toward zero, independent of the order of acquisition.
inline VECTOR2I Center( const VECTOR2I& aFirst, const VECTOR2I& aSecond )
{
    return VECTOR2I( int( ( int64_t( aFirst.x ) + aSecond.x ) / 2 ),
                     int( ( int64_t( aFirst.y ) + aSecond.y ) / 2 ) );
}


inline VECTOR2I Delta( const VECTOR2I& aCurrent, const VECTOR2I& aFirst,
                       const VECTOR2I& aSecond, AXIS aAxis )
{
    const VECTOR2I target = Center( aFirst, aSecond );
    const auto difference = []( int aTo, int aFrom )
    {
        const int64_t distance = int64_t( aTo ) - aFrom;

        if( distance < std::numeric_limits<int>::min() || distance > std::numeric_limits<int>::max() )
            throw std::overflow_error( "Midpoint translation exceeds coordinate range" );

        return int( distance );
    };

    return VECTOR2I( aAxis == AXIS::Y ? 0 : difference( target.x, aCurrent.x ),
                     aAxis == AXIS::X ? 0 : difference( target.y, aCurrent.y ) );
}
}
