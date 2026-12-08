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
 * @file multiboard_model.h
 *
 * Data model of an Altium-style multi-board design:
 *
 *  - a system schematic (.kicad_mbsch) places one board module per child KiCad project and wires
 *    the board entries (connectors) of those modules together with direct, wire, cable or harness
 *    connections carrying an explicit pin-to-pin map;
 *  - a multi-board assembly (.kicad_mbasm) places the child boards in 3D, either by an explicit
 *    transform or by mating a connector of one board onto a connector of another.
 *
 * Both files are KiCad-style S-expressions.  Child .kicad_pro/.kicad_sch/.kicad_pcb files are never
 * given fork-only tokens; everything multi-board lives in these two files.
 */

#ifndef MULTIBOARD_MODEL_H
#define MULTIBOARD_MODEL_H

#include <array>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

/// File format version written into .kicad_mbsch and .kicad_mbasm files (YYYYMMDD).
constexpr int MULTIBOARD_FILE_VERSION = 20261208;


/// One pin of a board entry and the child-board net it carries ("" when the pad has no net).
struct MB_PIN
{
    std::string number;
    std::string net;

    /// Pad centre in board coordinates (mm, Y down).  Only known for entries discovered from a
    /// live board; not stored in the system schematic and not part of equality.
    std::optional<std::array<double, 2>> at;

    bool operator==( const MB_PIN& aOther ) const
    {
        return number == aOther.number && net == aOther.net;
    }
};


/**
 * A board entry: a connector footprint of a child board that is exposed to the system level.
 * Position and side are in the child board's coordinates (mm, KiCad's Y-down board frame).
 */
struct MB_ENTRY
{
    std::string         ref;            ///< Reference designator, e.g. "J2"
    std::string         footprint;      ///< Library footprint id
    std::string         value;
    bool                bottom = false; ///< Mounted on the bottom side of its board
    double              x_mm = 0.0;
    double              y_mm = 0.0;
    double              rotation_deg = 0.0;
    std::vector<MB_PIN> pins;           ///< Sorted by natural pin number order

    int           PinCount() const { return static_cast<int>( pins.size() ); }
    const MB_PIN* FindPin( const std::string& aNumber ) const;

    bool operator==( const MB_ENTRY& aOther ) const = default;
};


/**
 * A child board placed on the system schematic.  Its entries are a snapshot of the child board
 * taken at the last "Import Changes"; the live board is compared against it to find stale data.
 */
struct MB_MODULE
{
    std::string           uuid;
    std::string           name;         ///< Designator shown on the sheet, e.g. "MAIN"
    std::string           project;      ///< Child .kicad_pro, relative to the system file
    double                x_mm = 0.0;   ///< Sheet position of the block's top-left corner
    double                y_mm = 0.0;
    double                width_mm = 76.2;
    std::vector<MB_ENTRY> entries;

    const MB_ENTRY* FindEntry( const std::string& aRef ) const;
    MB_ENTRY*       FindEntry( const std::string& aRef );

    /// Absolute paths of the child project files, resolved against the system file directory.
    std::filesystem::path ProjectPath( const std::filesystem::path& aBase ) const;
    std::filesystem::path PcbPath( const std::filesystem::path& aBase ) const;
    std::filesystem::path SchematicPath( const std::filesystem::path& aBase ) const;

    /// Height of the drawn block, which grows with the number of entries.
    double HeightMm() const;
};


enum class MB_CONNECTION_TYPE
{
    DIRECT,  ///< Board-to-board: the two connectors plug straight into each other
    WIRE,    ///< Individual wires
    CABLE,   ///< A cable assembly (ribbon, FFC ...)
    HARNESS  ///< A named harness of several cables/wires
};

std::string                       MbConnectionTypeToken( MB_CONNECTION_TYPE aType );
std::optional<MB_CONNECTION_TYPE> MbConnectionTypeFromToken( const std::string& aToken );
std::string                       MbConnectionTypeLabel( MB_CONNECTION_TYPE aType );


struct MB_PIN_LINK
{
    std::string from_pin;
    std::string to_pin;

    bool operator==( const MB_PIN_LINK& aOther ) const = default;
};


struct MB_CONNECTION
{
    std::string              uuid;
    MB_CONNECTION_TYPE       type = MB_CONNECTION_TYPE::DIRECT;
    std::string              from_module;
    std::string              from_entry;
    std::string              to_module;
    std::string              to_entry;
    std::string              harness;        ///< Harness / cable part name (optional)
    double                   length_mm = 0.0;
    std::vector<MB_PIN_LINK> pins;           ///< Explicit map; empty means 1:1 by pin number

    /**
     * The effective pin map: the explicit map, or the 1:1 map built from the "from" entry's pins
     * when no explicit map is stored.
     */
    std::vector<MB_PIN_LINK> EffectivePins( const MB_ENTRY* aFrom ) const;

    /// Swap two "to" pins of the explicit map (materialising the 1:1 map first if needed).
    bool SwapToPins( const MB_ENTRY* aFrom, const std::string& aToA, const std::string& aToB );
};


class MULTIBOARD_PARSE_ERROR : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};


/// The system schematic (.kicad_mbsch).
struct MB_SYSTEM
{
    std::string                name;
    int                        version = MULTIBOARD_FILE_VERSION;
    std::vector<MB_MODULE>     modules;
    std::vector<MB_CONNECTION> connections;

    /// Directory child project paths are relative to (the system file's directory).
    std::filesystem::path base_directory;

    const MB_MODULE* FindModule( const std::string& aName ) const;
    MB_MODULE*       FindModule( const std::string& aName );
    MB_CONNECTION*   FindConnection( const std::string& aUuid );

    /// Resolve an entry by module name and reference, or nullptr.
    const MB_ENTRY* FindEntry( const std::string& aModule, const std::string& aRef ) const;

    std::string Format() const;
    static MB_SYSTEM Parse( const std::string& aText );

    static MB_SYSTEM Load( const std::filesystem::path& aPath );
    void             Save( const std::filesystem::path& aPath ) const;
};


/// A cross-board net produced by propagating child nets through every connection.
struct MB_SYSTEM_NET
{
    std::string name;                                       ///< Chosen system-level name
    std::vector<std::pair<std::string, std::string>> board_nets; ///< (module, child net) members
    std::vector<std::string> pins;                          ///< "MODULE.REF.PIN" members
};

/**
 * Propagate nets across boards: child nets joined through any connection's pin map are merged.
 * Only nets that touch at least one connection are returned, sorted by name.
 */
std::vector<MB_SYSTEM_NET> MbPropagateNets( const MB_SYSTEM& aSystem );


// ---------------------------------------------------------------------------------------------
// Multi-board assembly (.kicad_mbasm)
// ---------------------------------------------------------------------------------------------

struct MB_PLACEMENT
{
    std::string           module;
    std::array<double, 3> translation{ 0.0, 0.0, 0.0 }; ///< mm
    std::array<double, 3> rotation{ 0.0, 0.0, 0.0 };    ///< degrees, applied X then Y then Z
    bool                  visible = true;
};


/**
 * Connector-to-connector mate: the moving board is placed so that its connector faces the fixed
 * board's connector, separated by the standoff along the fixed connector's mating axis.
 */
struct MB_MATE
{
    std::string uuid;
    std::string fixed_module;
    std::string fixed_entry;
    std::string moving_module;
    std::string moving_entry;
    double      standoff_mm = 8.5;   ///< Distance between the two mounting faces along the axis
    double      offset_x_mm = 0.0;   ///< Offset in the fixed connector's frame
    double      offset_y_mm = 0.0;
    double      rotate_deg = 0.0;    ///< Twist of the moving board about the mating axis
    bool        flip = false;        ///< Mate through the moving board (axes aligned, not opposed)
};


struct MB_ASSEMBLY
{
    std::string               system;  ///< .kicad_mbsch, relative to the assembly file
    std::vector<MB_PLACEMENT> boards;
    std::vector<MB_MATE>      mates;
    double                    min_board_clearance_mm = 1.0;

    std::filesystem::path base_directory;

    MB_PLACEMENT*       FindPlacement( const std::string& aModule );
    const MB_PLACEMENT* FindPlacement( const std::string& aModule ) const;
    const MB_MATE*      MateForMoving( const std::string& aModule ) const;
    MB_MATE*            MateForMoving( const std::string& aModule );

    std::filesystem::path SystemPath() const;

    std::string Format() const;
    static MB_ASSEMBLY Parse( const std::string& aText );

    static MB_ASSEMBLY Load( const std::filesystem::path& aPath );
    void               Save( const std::filesystem::path& aPath ) const;
};


/// Natural ordering for pin numbers ("2" < "10", "A2" < "A10").
bool MbPinLess( const std::string& aA, const std::string& aB );

/// Classification used by ERC and net naming.
bool MbIsGroundNet( const std::string& aNet );
bool MbIsPowerNet( const std::string& aNet );
bool MbIsAutoNet( const std::string& aNet );   ///< KiCad generated name ("Net-(..)", "unconnected-(..)")

std::string MbNewUuid();

#endif // MULTIBOARD_MODEL_H
