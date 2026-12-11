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

#ifndef MULTIBOARD_MB_TYPES_H
#define MULTIBOARD_MB_TYPES_H

#include <import_export.h>

#include <array>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

namespace MULTIBOARD
{

enum class PIN_ELECTRICAL_TYPE
{
    PASSIVE = 0,
    POWER_IN,
    POWER_OUT,
    GROUND,
    SIGNAL_IN,
    SIGNAL_OUT,
    BIDIRECTIONAL,
    UNCONNECTED
};

enum class CONN_TYPE
{
    DIRECT = 0, // Board-to-board mating connector (mezzanine / edge)
    WIRE,       // Point-to-point discrete wire
    CABLE,      // Multi-conductor ribbon / shielded cable
    HARNESS     // Multi-branch system harness
};

enum class ERC_SEVERITY
{
    INFO = 0,
    WARNING,
    ERR  // not ERROR: <wingdi.h> defines an ERROR macro on Windows
};

enum class ERC_CODE
{
    OK = 0,
    PIN_COUNT_MISMATCH,
    NET_NAME_CONFLICT,
    POWER_GROUND_SHORT,
    UNCONNECTED_MATING_PIN,
    STALE_CHILD_BOARD,
    REVERSED_PINOUT
};

enum class ECO_DIRECTION
{
    IMPORT_FROM_CHILD = 0, // Child board -> Multi-board schematic
    UPDATE_CHILD_BOARD     // Multi-board schematic -> Child board
};

struct MB_PIN
{
    std::string         number;
    std::string         name;
    std::string         net_name;
    PIN_ELECTRICAL_TYPE electrical_type = PIN_ELECTRICAL_TYPE::PASSIVE;
    double              pad_x_mm = 0.0;
    double              pad_y_mm = 0.0;
};

struct APIEXPORT MB_BOARD_ENTRY
{
    std::string         reference;     // e.g. "J1"
    std::string         value;         // e.g. "Conn_02x05_Odd_Even"
    std::string         footprint;     // e.g. "Connector_PinHeader_2.54mm:PinHeader_2x05_P2.54mm_Vertical"
    std::string         side = "top";  // "top" or "bottom"
    double              x_mm = 0.0;    // Board-local connector origin X (mm)
    double              y_mm = 0.0;    // Board-local connector origin Y (mm)
    double              rot_deg = 0.0; // Board-local orientation (deg)
    double              height_mm = 6.0;
    std::vector<MB_PIN> pins;

    const MB_PIN* FindPin( const std::string& aPinNumber ) const;
    MB_PIN*       FindPin( const std::string& aPinNumber );
};

struct APIEXPORT MB_MODULE
{
    std::string                 id;           // e.g. "motherboard"
    std::string                 title;        // e.g. "Main Controller Motherboard"
    std::string                 project_path; // Relative path to .kicad_pro
    std::string                 sch_path;     // Relative path to .kicad_sch
    std::string                 pcb_path;     // Relative path to .kicad_pcb
    std::string                 source_hash;  // Content fingerprint at last sync
    double                      sch_x_mm = 20.0;
    double                      sch_y_mm = 20.0;
    double                      sch_w_mm = 70.0;
    double                      sch_h_mm = 50.0;
    double                      board_w_mm = 80.0;
    double                      board_h_mm = 50.0;
    double                      board_thickness_mm = 1.6;
    std::vector<MB_BOARD_ENTRY> entries;

    const MB_BOARD_ENTRY* FindEntry( const std::string& aRef ) const;
    MB_BOARD_ENTRY*       FindEntry( const std::string& aRef );
};

struct MB_PIN_MAPPING
{
    std::string from_pin;
    std::string to_pin;
    std::string from_net;
    std::string to_net;
    std::string system_net;
    bool        swapped = false;
    ERC_CODE    status = ERC_CODE::OK;
};

struct MB_CONNECTION
{
    std::string                 id;           // e.g. "CONN_1"
    std::string                 label;        // e.g. "MEZZ_BUS"
    CONN_TYPE                   type = CONN_TYPE::DIRECT;
    std::string                 from_module;
    std::string                 from_entry;   // Connector ref on from_module
    std::string                 to_module;
    std::string                 to_entry;     // Connector ref on to_module
    double                      cable_length_mm = 0.0;
    std::string                 wire_gauge;
    std::vector<MB_PIN_MAPPING> pin_mappings;
};

struct MB_ERC_VIOLATION
{
    ERC_SEVERITY severity = ERC_SEVERITY::ERR;
    ERC_CODE     code = ERC_CODE::OK;
    std::string  connection_id;
    std::string  from_module;
    std::string  from_entry;
    std::string  from_pin;
    std::string  to_module;
    std::string  to_entry;
    std::string  to_pin;
    std::string  message;
};

struct MB_ECO_ACTION
{
    std::string   id;
    bool          enabled = true;
    ECO_DIRECTION direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
    std::string   category;    // e.g. "Add Entry", "Update Pin Net", "Swap Pin", "Refresh Hash"
    std::string   module_id;
    std::string   target;      // e.g. "J1.3" or "motherboard"
    std::string   old_value;
    std::string   new_value;
    std::string   description;
};

struct APIEXPORT MB_SCHEMATIC
{
    int                        version = 20261208;
    std::string                generator = "backplane_kicad";
    std::string                title;
    std::string                assembly_path; // Optional relative path to .kicad_mbasm
    std::filesystem::path      base_dir;
    std::vector<MB_MODULE>     modules;
    std::vector<MB_CONNECTION> connections;

    const MB_MODULE*     FindModule( const std::string& aId ) const;
    MB_MODULE*           FindModule( const std::string& aId );
    const MB_CONNECTION* FindConnection( const std::string& aId ) const;
    MB_CONNECTION*       FindConnection( const std::string& aId );

    std::filesystem::path ResolvePath( const std::string& aRelOrAbs ) const;

    static MB_SCHEMATIC Load( const std::filesystem::path& aPath );
    void                Save( const std::filesystem::path& aPath ) const;
    std::string         ToSExpr() const;
    static MB_SCHEMATIC FromSExpr( const std::string& aText );
};

struct MB_TRANSFORM_3D
{
    std::array<double, 3> translation_mm{ 0.0, 0.0, 0.0 };
    std::array<double, 3> rotation_deg{ 0.0, 0.0, 0.0 }; // XYZ Euler degrees
};

struct MB_ASM_INSTANCE
{
    std::string     id;
    std::string     module_id; // Optional link to MB_MODULE::id
    std::string     pcb_path;
    bool            fixed = false;
    MB_TRANSFORM_3D transform;
};

struct MB_CONNECTOR_MATE
{
    std::string id;
    std::string from_instance;
    std::string from_connector; // e.g. "J1"
    std::string to_instance;
    std::string to_connector;   // e.g. "J1"
    double      standoff_mm = 8.0;
    double      offset_x_mm = 0.0;
    double      offset_y_mm = 0.0;
    bool        flip = true;    // Face-to-face mating (Rx = 180 deg)
    double      rotate_deg = 0.0;
};

struct MB_COLLISION_INFO
{
    std::string           first_instance;
    std::string           first_component; // "BOARD" or footprint ref e.g. "U1"
    std::string           second_instance;
    std::string           second_component;
    double                clearance_mm = 0.0; // Negative = penetration depth
    std::array<double, 3> overlap_min{ 0.0, 0.0, 0.0 };
    std::array<double, 3> overlap_max{ 0.0, 0.0, 0.0 };
};

struct APIEXPORT MB_ASSEMBLY
{
    int                            version = 20261208;
    std::string                    generator = "backplane_kicad";
    std::string                    name;
    std::string                    schematic_path; // Optional relative path to .kicad_mbsch
    std::filesystem::path          base_dir;
    std::vector<MB_ASM_INSTANCE>   instances;
    std::vector<MB_CONNECTOR_MATE> mates;

    const MB_ASM_INSTANCE* FindInstance( const std::string& aId ) const;
    MB_ASM_INSTANCE*       FindInstance( const std::string& aId );
    std::filesystem::path  ResolvePath( const std::string& aRelOrAbs ) const;

    static MB_ASSEMBLY Load( const std::filesystem::path& aPath );
    void               Save( const std::filesystem::path& aPath ) const;
    std::string        ToSExpr() const;
    static MB_ASSEMBLY FromSExpr( const std::string& aText );
};

// String conversion helpers
APIEXPORT std::string         ConnTypeToString( CONN_TYPE aType );
APIEXPORT CONN_TYPE           ConnTypeFromString( const std::string& aStr );
APIEXPORT std::string         PinTypeToString( PIN_ELECTRICAL_TYPE aType );
APIEXPORT PIN_ELECTRICAL_TYPE PinTypeFromString( const std::string& aStr );
APIEXPORT std::string         ErcCodeToString( ERC_CODE aCode );
APIEXPORT std::string         ErcSeverityToString( ERC_SEVERITY aSev );
APIEXPORT PIN_ELECTRICAL_TYPE ClassifyNetElectricalType( const std::string& aNetName );

} // namespace MULTIBOARD

#endif // MULTIBOARD_MB_TYPES_H
