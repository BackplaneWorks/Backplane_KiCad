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

#ifndef MULTIBOARD_MB_ERC_H
#define MULTIBOARD_MB_ERC_H

#include <multiboard/mb_types.h>

#include <string>
#include <vector>

namespace MULTIBOARD
{

struct MB_SYSTEM_NET_ENDPOINT
{
    std::string module_id;
    std::string entry_ref;
    std::string pin_number;
    std::string local_net;
};

struct MB_SYSTEM_NET
{
    std::string                         name;
    PIN_ELECTRICAL_TYPE                 electrical_type = PIN_ELECTRICAL_TYPE::PASSIVE;
    std::vector<MB_SYSTEM_NET_ENDPOINT> endpoints;
};

struct MB_BOM_ROW
{
    std::string module_id;
    std::string reference;
    std::string value;
    std::string footprint;
    std::string category; // "Board Module", "Connector", "Component", "Cable/Harness"
    int         quantity = 1;
};

/// Run all 6 Cross-Board ERC checks on a multi-board schematic, updating each
/// MB_PIN_MAPPING::status in-place and returning all violations.
/// Checks:
///   1. PIN_COUNT_MISMATCH
///   2. NET_NAME_CONFLICT
///   3. POWER_GROUND_SHORT
///   4. UNCONNECTED_MATING_PIN
///   5. STALE_CHILD_BOARD
///   6. REVERSED_PINOUT
APIEXPORT std::vector<MB_ERC_VIOLATION> RunCrossBoardErc( MB_SCHEMATIC& aSchematic,
                                                          bool          aCheckStaleOnDisk = true );

/// Swap the to_pin / to_net mapping between two pin mapping indices on a connection.
APIEXPORT bool SwapConnectionPins( MB_SCHEMATIC& aSchematic, const std::string& aConnectionId,
                                   size_t aRowA, size_t aRowB );

/// Reverse all to_pin mappings on a connection (1..N <-> N..1) to fix a reversed connector.
APIEXPORT bool ReverseConnectionPinout( MB_SCHEMATIC& aSchematic, const std::string& aConnectionId );

/// Propagate nets across all connections to build the unified system netlist.
APIEXPORT std::vector<MB_SYSTEM_NET> BuildSystemNetlist( const MB_SCHEMATIC& aSchematic );

/// Build an aggregated multi-board BOM across all child boards and cable/harness connections.
APIEXPORT std::vector<MB_BOM_ROW> BuildMultiBoardBom( const MB_SCHEMATIC& aSchematic );

/// Format ERC report as JSON or human-readable text.
APIEXPORT std::string FormatErcReportJson( const MB_SCHEMATIC&                  aSchematic,
                                           const std::vector<MB_ERC_VIOLATION>& aViolations );
APIEXPORT std::string FormatErcReportText( const MB_SCHEMATIC&                  aSchematic,
                                           const std::vector<MB_ERC_VIOLATION>& aViolations );

/// Format System Netlist as JSON.
APIEXPORT std::string FormatSystemNetlistJson( const MB_SCHEMATIC&               aSchematic,
                                               const std::vector<MB_SYSTEM_NET>& aNets );

/// Format Multi-Board BOM as CSV or JSON.
APIEXPORT std::string FormatBomCsv( const std::vector<MB_BOM_ROW>& aRows );
APIEXPORT std::string FormatBomJson( const std::vector<MB_BOM_ROW>& aRows );

} // namespace MULTIBOARD

#endif // MULTIBOARD_MB_ERC_H
