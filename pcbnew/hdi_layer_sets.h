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

#pragma once

#include <cstdlib>
#include <board.h>

namespace HDI
{
inline LSET SignalLayers( const BOARD& aBoard )
{
    LSET layers;

    for( PCB_LAYER_ID layer : aBoard.GetEnabledLayers().CuStack() )
    {
        LAYER_T type = aBoard.GetLayerType( layer );

        if( type == LT_SIGNAL || type == LT_MIXED )
            layers.set( layer );
    }

    return layers;
}


inline LSET Planes( const BOARD& aBoard )
{
    LSET layers;

    for( PCB_LAYER_ID layer : aBoard.GetEnabledLayers().CuStack() )
    {
        if( aBoard.GetLayerType( layer ) == LT_POWER )
            layers.set( layer );
    }

    return layers;
}


enum class SPAN { NONE, THROUGH, BLIND, BURIED };

// Matrix indices are physical stack positions, never KiCad layer IDs.
// These describe geometry only. Routing and DRC still evaluate the board rules.
inline SPAN Span( int aRow, int aCol, int aCount )
{
    if( aRow < 0 || aCol < 0 || aRow >= aCount || aCol >= aCount || aRow == aCol )
        return SPAN::NONE;

    bool front = aRow == 0 || aCol == 0;
    bool back = aRow == aCount - 1 || aCol == aCount - 1;

    if( front && back )
        return SPAN::THROUGH;

    return front || back ? SPAN::BLIND : SPAN::BURIED;
}


inline bool MicroviaPair( int aRow, int aCol, int aCount )
{
    return aCount > 2 && Span( aRow, aCol, aCount ) != SPAN::NONE
           && std::abs( aRow - aCol ) == 1;
}
}
