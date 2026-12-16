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

#pragma once

#include "openems_board_extractor.h"

#include <wx/panel.h>

#include <vector>

namespace OPENEMS
{

/**
 * Interactive 2D preview canvas displaying extracted PCB geometry, graded Yee FDTD mesh,
 * lumped/microstrip port locations, and color-mapped |E(x,y)| field distribution.
 */
class OPENEMS_FIELD_CANVAS : public wxPanel
{
public:
    explicit OPENEMS_FIELD_CANVAS( wxWindow* aParent );

    void SetModel( const BOARD_EM_MODEL& aModel );
    void SetFieldData( int aNx, int aNy, const std::vector<float>& aFieldSliceXY, double aSliceZMm );
    void ClearFieldData();

    void SetShowMesh( bool aShow );
    void SetShowCopper( bool aShow );
    void SetShowField( bool aShow );
    void SetShowPorts( bool aShow );
    void SetLogScale( bool aLogScale );

private:
    void onPaint( wxPaintEvent& aEvent );
    void onSize( wxSizeEvent& aEvent );

    static wxColour mapFieldColour( double aNorm );

    BOARD_EM_MODEL     m_model;
    bool               m_hasModel = false;

    int                m_fieldNx  = 0;
    int                m_fieldNy  = 0;
    double             m_sliceZMm = 0.0;
    std::vector<float> m_fieldSliceXY;

    bool               m_showMesh   = true;
    bool               m_showCopper = true;
    bool               m_showField  = true;
    bool               m_showPorts  = true;
    bool               m_logScale   = true;
};

} // namespace OPENEMS
