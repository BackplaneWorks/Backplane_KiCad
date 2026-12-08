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
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/gpl-3.0.html
 */

#pragma once

/**
 * Class id passed to the PCB kiface's KIFACE::CreateKiWindow() to get (or raise) the Multi-Board
 * Design window.  It lives outside FRAME_T: the window is a plain top-level frame owned by the
 * PCB kiface, not a KIWAY_PLAYER, so no FRAME_T-indexed tables change.
 *
 * The usual entry point is KIFACE::IfaceOrAddress( KIFACE_MULTIBOARD_OPEN ), a
 * KIFACE_MULTIBOARD_OPEN_FN that creates or raises the window and opens a design in it.
 */
constexpr int KIFACE_MULTIBOARD_FRAME = 0x4D420001;

/// IfaceOrAddress() id of the "open this .kicad_mbsch/.kicad_mbasm in the frame" entry point.
constexpr int KIFACE_MULTIBOARD_OPEN = 0x4D420002;

class KIWAY;
class wxString;
class wxWindow;

/// Open (or create, when aCreate is set) a .kicad_mbsch / .kicad_mbasm in the Multi-Board window.
using KIFACE_MULTIBOARD_OPEN_FN = bool ( * )( wxWindow* aParent, KIWAY* aKiway,
                                              const wxString& aPath, bool aCreate );

#define FILEEXT_MULTIBOARD_SCH wxT( "kicad_mbsch" )
#define FILEEXT_MULTIBOARD_ASM wxT( "kicad_mbasm" )
