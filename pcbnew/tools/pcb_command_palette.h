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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef PCB_COMMAND_PALETTE_H
#define PCB_COMMAND_PALETTE_H

#include <vector>

class BOARD;
class PCB_BASE_FRAME;
struct COMMAND_PALETTE_ITEM;

namespace PCB_COMMAND_PALETTE
{
/// What the person types first to list each kind of place
constexpr wchar_t SCOPE_FOOTPRINT = L'@';
constexpr wchar_t SCOPE_NET = L'#';
constexpr wchar_t SCOPE_LAYER = L':';

/**
 * List the places of a board the command palette can go to: every footprint (by reference,
 * also found by value and library name), every named net, and every enabled layer.
 *
 * @param aFrame does the going when an item is run; with a null frame the items are listed
 *               but do nothing (their @c run is empty).
 */
void CollectPlaces( BOARD* aBoard, PCB_BASE_FRAME* aFrame, std::vector<COMMAND_PALETTE_ITEM>& aItems );

/**
 * Give the board editor's palette these places.  Called once when the pcbnew library starts.
 */
void Register();
} // namespace PCB_COMMAND_PALETTE

#endif // PCB_COMMAND_PALETTE_H
