/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.TXT for contributors.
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

#include <glm/glm.hpp>
#include <algorithm>
#include <limits>


// Accumulate individual world-space boxes in camera axes. Combining boxes before
// rotation would include the empty corners between widely spaced components.
class RENDER_FOCUS
{
public:
    explicit RENDER_FOCUS( glm::mat3 aRotation ) : m_rotation( aRotation ) {}

    void Add( glm::vec3 aMin, glm::vec3 aMax )
    {
        for( float x : { aMin.x, aMax.x } )
            for( float y : { aMin.y, aMax.y } )
                for( float z : { aMin.z, aMax.z } )
                {
                    glm::vec3 p = m_rotation * glm::vec3( x, y, z );
                    m_min = glm::min( m_min, p );
                    m_max = glm::max( m_max, p );
                }
    }

    glm::vec3 Center() const
    {
        return glm::transpose( m_rotation ) * ( ( m_min + m_max ) * 0.5f );
    }

    // The near face of the projected box must fit both axes of the perspective
    // frustum. Orthographic rays have no depth-dependent magnification.
    float Distance( float aTanHalfX, float aTanHalfY, float aMargin, float aNear ) const
    {
        glm::vec3 halfSize = ( m_max - m_min ) * 0.5f;
        float d = std::max( ( halfSize.x + aMargin ) / aTanHalfX,
                            ( halfSize.y + aMargin ) / aTanHalfY );

        return aNear > 0 ? halfSize.z + std::max( d, aNear ) : d;
    }

private:
    glm::mat3 m_rotation;
    glm::vec3 m_min{ std::numeric_limits<float>::max() };
    glm::vec3 m_max{ std::numeric_limits<float>::lowest() };
};
