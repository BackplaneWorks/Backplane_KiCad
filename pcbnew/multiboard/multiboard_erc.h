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
 * @file multiboard_erc.h
 *
 * Cross-board electrical rules check and the ECO (engineering change order) planner that keeps
 * the system schematic and the child boards in step.  Everything here works on the data model
 * only; reading and writing real child boards lives in multiboard_board.h.
 */

#ifndef MULTIBOARD_ERC_H
#define MULTIBOARD_ERC_H

#include "multiboard_model.h"

#include <map>


/// What the live child boards look like right now (read from their .kicad_pcb files).
struct MB_LIVE_MODULE
{
    bool                  loaded = false;
    std::string           error;            ///< Why the board could not be read
    std::vector<MB_ENTRY> entries;          ///< Discovered board entries
    double                thickness_mm = 1.6;
    std::filesystem::path pcb;
};

using MB_LIVE = std::map<std::string, MB_LIVE_MODULE>;   ///< keyed by module name


enum class MB_ERC_CODE
{
    PIN_COUNT_MISMATCH,      ///< Mating connectors with different pin counts
    NET_NAME_CONFLICT,       ///< Two differently named signals joined by a connection
    POWER_GROUND_SHORT,      ///< A power net joined to a ground net across boards
    POWER_RAIL_CONFLICT,     ///< Two different power rails joined across boards
    UNCONNECTED_MATING_PIN,  ///< A pin carries a net on one side and nothing on the other
    STALE_CHILD,             ///< Snapshot in the system schematic differs from the child board
    REVERSED_PINOUT,         ///< The pin map matches far better when reversed
    MISSING_ENTRY,           ///< A connection references a connector that does not exist
    MISSING_CHILD,           ///< The child board file cannot be read
    MISSING_PIN              ///< A pin map references a pin the connector does not have
};

enum class MB_SEVERITY
{
    ERROR,
    WARNING
};

struct MB_ERC_ITEM
{
    MB_ERC_CODE code;
    MB_SEVERITY severity;
    std::string message;
    std::string connection;   ///< uuid of the connection, if any
    std::string module;
    std::string entry;
    std::string pin;
};

std::string MbErcCodeToken( MB_ERC_CODE aCode );       ///< e.g. "power_ground_short"
std::string MbErcCodeTitle( MB_ERC_CODE aCode );       ///< e.g. "Power to ground short"


/// Status of one pin-to-pin link as shown in the Connection Manager.
enum class MB_LINK_STATUS
{
    OK,
    SPARE,          ///< No net on either side (both pins unused)
    AUTO_NAMED,     ///< One side's net is auto-named: Update Child Boards will rename it
    NET_CONFLICT,
    POWER_SHORT,
    RAIL_CONFLICT,
    UNCONNECTED,
    MISSING_PIN
};

std::string MbLinkStatusLabel( MB_LINK_STATUS aStatus );

struct MB_LINK_ROW
{
    size_t             connection = 0;   ///< index into MB_SYSTEM::connections
    MB_CONNECTION_TYPE type = MB_CONNECTION_TYPE::DIRECT;
    std::string        from_module, from_entry, from_pin, from_net;
    std::string        to_module, to_entry, to_pin, to_net;
    std::string        system_net;
    MB_LINK_STATUS     status = MB_LINK_STATUS::OK;
};

/// One row per mapped pin of every connection, in connection then pin order.
std::vector<MB_LINK_ROW> MbConnectionRows( const MB_SYSTEM& aSystem );

/// Classify one pin pair by the two child nets it joins.
MB_LINK_STATUS MbClassifyLink( const std::string& aFromNet, const std::string& aToNet );

/**
 * Run the cross-board ERC on the system schematic.  When @a aLive is given the snapshot of every
 * module is also compared against its live child board (stale / missing child checks).
 */
std::vector<MB_ERC_ITEM> MbRunErc( const MB_SYSTEM& aSystem, const MB_LIVE* aLive );


// ---------------------------------------------------------------------------------------------
// ECO
// ---------------------------------------------------------------------------------------------

enum class MB_ECO_KIND
{
    // Import changes: child boards -> system schematic
    ADD_ENTRY,
    REMOVE_ENTRY,
    UPDATE_ENTRY,
    // Update child boards: system schematic -> child boards
    RENAME_NET,     ///< Rename a child board net (auto-named) to the system net name
    ASSIGN_NET      ///< Put an unconnected connector pad on the system net
};

struct MB_ECO_ACTION
{
    MB_ECO_KIND kind;
    std::string module;
    std::string entry;
    std::string pin;
    std::string before;
    std::string after;
    bool        enabled = true;
    std::string affects;   ///< Connections (and for board writes, the file) the action touches

    std::string Describe() const;
    bool        IsImport() const { return kind == MB_ECO_KIND::ADD_ENTRY
                                          || kind == MB_ECO_KIND::REMOVE_ENTRY
                                          || kind == MB_ECO_KIND::UPDATE_ENTRY; }
};

/// Compare every module snapshot against its live board and list the changes to import.
std::vector<MB_ECO_ACTION> MbPlanImport( const MB_SYSTEM& aSystem, const MB_LIVE& aLive );

/// Apply the enabled import actions to the system schematic snapshot.  Returns the count applied.
int MbApplyImport( MB_SYSTEM& aSystem, const MB_LIVE& aLive,
                   const std::vector<MB_ECO_ACTION>& aActions );

/**
 * Work out which child-board nets must change so every connection carries one consistently
 * named signal: auto-named nets are renamed and unconnected pads are assigned to the named net
 * on the other side.  Conflicts between two user-named nets are left to the designer.
 */
std::vector<MB_ECO_ACTION> MbPlanUpdateChildren( const MB_SYSTEM& aSystem );

#endif // MULTIBOARD_ERC_H
