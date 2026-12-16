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

#include <geometry/eda_angle.h>
#include <wx/string.h>

class PCB_SELECTION;
class BOARD_COMMIT;


/**
 * A rigid rotation relative to the untouched selection.  Previewing changes only
 * the angle.  Discarding this object cancels even lossy transforms (rectangles
 * become polygons on non-cardinal rotations).
 */
class INTERACTIVE_ROTATION
{
public:
    INTERACTIVE_ROTATION( const PCB_SELECTION& aSelection, const VECTOR2I& aPivot );

    void Start( const VECTOR2D& aCursor );
    void Update( const VECTOR2D& aCursor );

    /// Advance the absolute orientation to the next grid line in the signed direction.
    void Step( EDA_ANGLE aSignedStep );

    enum class RESULT { PASS, EDIT, ACCEPT, CANCEL };

    /// Edit the absolute orientation. A partial number keeps the last valid preview.
    RESULT Key( int aKey, bool aShift = false );
    void SelectAll();
    wxString Readout() const;
    bool Typing() const { return !m_text.empty(); }
    bool CanAccept() const { return m_valid; }
    size_t Caret() const { return m_caret; }
    size_t Anchor() const { return m_anchor; }

    const VECTOR2I& Pivot() const { return m_pivot; }
    EDA_ANGLE ReferenceRay() const { return m_referenceRay; }
    EDA_ANGLE Delta() const { return m_delta; }
    EDA_ANGLE Orientation() const { return ( m_initial + m_delta ).Normalize180(); }

    /// Stage a single rotation, refusing empty moves and out-of-bounds coordinates.
    bool Apply( BOARD_COMMIT& aCommit, unsigned aPadding = 0 ) const;

private:
    const PCB_SELECTION& m_selection;
    VECTOR2I             m_pivot;
    EDA_ANGLE            m_initial;
    EDA_ANGLE            m_referenceRay;
    EDA_ANGLE            m_delta;
    EDA_ANGLE            m_mouseDelta;
    wxString             m_text;
    size_t               m_caret = 0;
    size_t               m_anchor = 0;
    bool                 m_valid = true;
};
