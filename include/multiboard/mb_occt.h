/*
 * This program source code file is part of Backplane KiCad, a free EDA CAD application.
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
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once

#include <multiboard/mb_discovery.h>
#include <TopoDS_Shape.hxx>
#include <cmath>
#include <map>

namespace MULTIBOARD
{
constexpr double PI = 3.14159265358979323846;
constexpr double DEG2RAD = PI / 180.0;

using V3 = std::array<double, 3>;

inline V3 Sub( const V3& a, const V3& b ) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
inline double Dot( const V3& a, const V3& b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
inline V3 Cross( const V3& a, const V3& b )
{
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}
inline V3 Normalize( const V3& v )
{
    const double n = std::sqrt( Dot( v, v ) );
    if( n < 1e-12 )
        return { 0, 0, 1 };
    return { v[0] / n, v[1] / n, v[2] / n };
}

struct TRI_3D
{
    V3            v0, v1, v2;
    V3            normal;
    unsigned char r = 120, g = 120, b = 120;
};

struct STEP_MODEL_CACHE_ENTRY
{
    TopoDS_Shape        shape;
    std::vector<TRI_3D> triangles;
    bool                valid = false;
};


const STEP_MODEL_CACHE_ENTRY& LoadOrGetStepModel( const std::string& aPath );
MB_TRANSFORM_3D ComponentLocalToBoardTransform( const MB_COMPONENT_3D& aComp, double aBoardThick );
std::vector<MB_COLLISION_INFO> RunPartLevelOcctCollisions(
        const MB_ASSEMBLY& aAssembly, const std::map<std::string, MB_PCB_GEOMETRY>& aGeoms );
} // namespace MULTIBOARD
