/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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

#include <vector>

class SCHEMATIC;
class SCH_EDIT_FRAME;
struct COMMAND_PALETTE_ITEM;

namespace SCH_COMMAND_PALETTE
{
constexpr wchar_t SCOPE_SYMBOL = L'@';
constexpr wchar_t SCOPE_SHEET = L':';

/// Without a frame, collect searchable entries only (no callbacks).
void CollectPlaces( const SCHEMATIC& aSchematic, SCH_EDIT_FRAME* aFrame,
                    std::vector<COMMAND_PALETTE_ITEM>& aItems );
void Register();
}
