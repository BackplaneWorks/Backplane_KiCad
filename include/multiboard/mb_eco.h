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

#ifndef MULTIBOARD_MB_ECO_H
#define MULTIBOARD_MB_ECO_H

#include <multiboard/mb_types.h>

#include <string>
#include <vector>

namespace MULTIBOARD
{

struct MB_ECO_RESULT
{
    int                      applied_count = 0;
    int                      skipped_count = 0;
    std::vector<std::string> log;
    std::vector<std::string> errors;
};

/// Compute previewable Import ECO actions (Child Boards -> Multi-Board Schematic):
/// detects added/removed connectors, changed pin counts, updated net names, moved connectors,
/// and stale child board hashes.
APIEXPORT std::vector<MB_ECO_ACTION> ComputeImportEco( const MB_SCHEMATIC& aSchematic );

/// Compute previewable Push ECO actions (Multi-Board Schematic -> Child Boards):
/// detects pin-swaps and system net propagations that differ from the child .kicad_pcb pad nets.
APIEXPORT std::vector<MB_ECO_ACTION> ComputePushEco( const MB_SCHEMATIC& aSchematic );

/// Apply enabled ECO actions (either Import or Push).
/// For IMPORT_FROM_CHILD, updates aSchematic in-place.
/// For UPDATE_CHILD_BOARD, atomically updates the target child .kicad_pcb pad net assignments
/// (preserving upstream KiCad S-expression format) and refreshes the module's source_hash.
APIEXPORT MB_ECO_RESULT ApplyEcoActions( MB_SCHEMATIC&                     aSchematic,
                                         const std::vector<MB_ECO_ACTION>& aActions );

/// Format ECO actions as JSON.
APIEXPORT std::string FormatEcoActionsJson( const std::vector<MB_ECO_ACTION>& aActions );

} // namespace MULTIBOARD

#endif // MULTIBOARD_MB_ECO_H
