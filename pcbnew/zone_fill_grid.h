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
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <math/box2.h>
#include <algorithm>
#include <cstdint>
#include <limits>


namespace ZONE_FILL_GRID
{
// A tile origin lies inside the bounding box, but its offset from a negative
// origin can exceed INT_MAX.  Only the last tile's far edge may need clipping.
inline BOX2I Core( const BOX2I& aBounds, int aColumns, int aSize, int aIndex )
{
    const int64_t x = aBounds.GetX() + int64_t( aIndex % aColumns ) * aSize;
    const int64_t y = aBounds.GetY() + int64_t( aIndex / aColumns ) * aSize;
    constexpr int64_t limit = std::numeric_limits<int>::max();

    return BOX2I( VECTOR2I( static_cast<int>( x ), static_cast<int>( y ) ),
                  BOX2I::SizeVec( std::min<int64_t>( aSize, limit - x ),
                                  std::min<int64_t>( aSize, limit - y ) ) );
}
}
