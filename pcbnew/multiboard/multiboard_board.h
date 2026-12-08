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

/**
 * @file multiboard_board.h
 *
 * The bridge between the multi-board model and real KiCad child boards: board entry discovery
 * from BOARD/FOOTPRINT/PAD objects, loading every child of a system, and writing "Update Child
 * Boards" ECO actions back into the child .kicad_pcb files.
 */

#ifndef MULTIBOARD_BOARD_H
#define MULTIBOARD_BOARD_H

#include "multiboard_erc.h"

#include <memory>

class BOARD;
class FOOTPRINT;
class REPORTER;


/**
 * True when a footprint is exposed as a board entry.  A footprint field "Board Entry" set to
 * "yes"/"no" decides explicitly; otherwise connectors are recognised by reference prefix (J, P,
 * CN, X, CON) or a "Connector" footprint library, with at least two numbered pads.
 */
bool MbIsBoardEntry( const FOOTPRINT& aFootprint );

/// Build a board entry (pose, pins and nets) from a footprint.
MB_ENTRY MbEntryFromFootprint( const FOOTPRINT& aFootprint );

/// Every board entry of a board, sorted by reference.
std::vector<MB_ENTRY> MbDiscoverEntries( const BOARD& aBoard );

/**
 * Load a child board from disk together with its .kicad_pro (loaded passively, without taking the
 * project lock) so text variables, ${KIPRJMOD} 3D model paths and library tables resolve exactly
 * as in the board editor.  The project is unloaded again when the last reference to the board
 * goes away.  Throws std::runtime_error on failure.
 */
std::shared_ptr<BOARD> MbLoadChildBoard( const std::filesystem::path& aPcb );

/// Load every module's child board and discover its live entries.
MB_LIVE MbLoadLive( const MB_SYSTEM& aSystem );

/**
 * Create a board module for a child project: name from the project, entries discovered from its
 * board.  The project path is stored relative to the system file directory.
 */
MB_MODULE MbCreateModule( const MB_SYSTEM& aSystem, const std::filesystem::path& aProject,
                          const std::string& aName );

/**
 * Write the enabled "Update Child Boards" actions into the child boards.  Each touched board is
 * loaded, edited and saved once; the system snapshot is refreshed from the saved boards.
 * Returns the number of actions applied.
 */
int MbApplyUpdateChildren( MB_SYSTEM& aSystem, const std::vector<MB_ECO_ACTION>& aActions,
                           REPORTER* aReporter );

#endif // MULTIBOARD_BOARD_H
