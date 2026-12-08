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
 * @file multiboard_assembly.h
 *
 * Multi-board 3D assembly: connector-to-connector mate solving, real solid geometry of every child
 * board (exported with KiCad's own STEP exporter), part-level interference detection, triangle
 * meshes for the 3D view, and unified STEP export through pcbnew/assembly's ASSEMBLY_EXPORTER.
 */

#ifndef MULTIBOARD_ASSEMBLY_H
#define MULTIBOARD_ASSEMBLY_H

#include "multiboard_erc.h"

#include <assembly/assembly_model.h>

#include <TopoDS_Shape.hxx>
#include <gp_Trsf.hxx>

#include <array>
#include <functional>
#include <map>
#include <memory>

class REPORTER;


/// A board placed in 3D, in assembly coordinates (mm, Z up, board bottom face at Z=0 locally).
struct MB_RESOLVED_BOARD
{
    std::string           module;
    std::filesystem::path pcb;
    gp_Trsf               transform;
    double                thickness_mm = 1.6;
    bool                  visible = true;
    const MB_MATE*        mate = nullptr;   ///< The mate that placed this board, if any
};

struct MB_RESOLVED_ASSEMBLY
{
    std::vector<MB_RESOLVED_BOARD> boards;
    std::vector<std::string>       errors;

    const MB_RESOLVED_BOARD* Find( const std::string& aModule ) const;
};

/**
 * Local frame of a board entry in its board's STEP coordinates: origin at the connector origin
 * on the face it is mounted on, Z along the outward normal of that face, X along the footprint's
 * rotation.
 */
gp_Trsf MbEntryFrame( const MB_ENTRY& aEntry, double aBoardThicknessMm );

/// Transform of the moving board that mates its connector onto the fixed connector.
gp_Trsf MbMateTransform( const gp_Trsf& aFixedBoard, const MB_ENTRY& aFixedEntry,
                         double aFixedThickness, const MB_ENTRY& aMovingEntry,
                         double aMovingThickness, const MB_MATE& aMate );

/// Placement transform: rotation X, then Y, then Z (degrees), then translation (mm).
gp_Trsf MbPlacementTransform( const std::array<double, 3>& aTranslation,
                              const std::array<double, 3>& aRotationDeg );

/// Split a rigid transform into translation and X-then-Y-then-Z Euler angles (degrees).
void MbDecomposeTransform( const gp_Trsf& aTransform, std::array<double, 3>& aTranslation,
                           std::array<double, 3>& aRotationDeg );

/**
 * Solve every board's transform.  Boards that are the moving side of a mate follow their fixed
 * board (chains are allowed, cycles are reported); other boards use their placement.
 */
MB_RESOLVED_ASSEMBLY MbResolveAssembly( const MB_ASSEMBLY& aAssembly, const MB_SYSTEM& aSystem,
                                        const MB_LIVE& aLive );

/**
 * Check every connector mate physically: with the solved transforms, each mapped pin pair (the
 * system connection's pin map between the two connectors, or 1:1) must land on the same XY
 * position.  A mate whose pins meet a different pin of the other connector is reported as a
 * reversed/rotated pinout with the rotation that would fix it.
 */
std::vector<MB_ERC_ITEM> MbCheckMatePins( const MB_RESOLVED_ASSEMBLY& aResolved,
                                          const MB_ASSEMBLY& aAssembly, const MB_SYSTEM& aSystem,
                                          const MB_LIVE& aLive );

/// The resolved assembly as a pcbnew/assembly manifest (one board instance per child board).
ASSEMBLY_MANIFEST MbToAssemblyManifest( const MB_RESOLVED_ASSEMBLY& aResolved,
                                        const std::string& aName );


// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

/// Export one child board to STEP with KiCad's EXPORTER_STEP (board body + component models).
bool MbExportBoardStep( const std::filesystem::path& aPcb, const std::filesystem::path& aStep,
                        REPORTER* aReporter );

struct MB_MESH_VERTEX
{
    float pos[3];
    float normal[3];
};

/// One solid of a child board (the board body or one component) in board coordinates.
struct MB_PART
{
    std::string                 name;          ///< Reference designator, or board name
    bool                        board_body = false;
    TopoDS_Shape                shape;
    std::vector<MB_MESH_VERTEX> triangles;     ///< 3 vertices per triangle
    std::vector<std::array<uint8_t, 3>> colors; ///< One colour per triangle
    std::array<double, 3>       box_min{ 0, 0, 0 };
    std::array<double, 3>       box_max{ 0, 0, 0 };
};

struct MB_BOARD_GEOMETRY
{
    std::string          module;
    std::vector<MB_PART> parts;
    size_t               TriangleCount() const;
};

/**
 * Read a board STEP produced by MbExportBoardStep: one part per top-level component with its
 * XCAF colours, tessellated for display.
 */
MB_BOARD_GEOMETRY MbLoadBoardGeometry( const std::string& aModule, const std::filesystem::path& aStep );

/**
 * Geometry cache: exports each child board to STEP once per board file modification and keeps
 * the parsed parts.  The cache directory defaults to the system's temp directory.
 */
class MB_GEOMETRY_CACHE
{
public:
    explicit MB_GEOMETRY_CACHE( std::filesystem::path aDirectory = {} );

    const MB_BOARD_GEOMETRY& Get( const std::string& aModule, const std::filesystem::path& aPcb,
                                  REPORTER* aReporter = nullptr );

    std::filesystem::path StepFor( const std::filesystem::path& aPcb ) const;

private:
    struct ENTRY
    {
        std::filesystem::file_time_type stamp;
        MB_BOARD_GEOMETRY               geometry;
    };

    std::filesystem::path        m_directory;
    std::map<std::string, ENTRY> m_entries;
};


enum class MB_INTERFERENCE_KIND
{
    COLLISION,         ///< Solids of two boards overlap
    BOARD_CLEARANCE,   ///< Two board bodies are closer than the minimum clearance
    MATED              ///< Expected contact between the two mated connectors
};

struct MB_INTERFERENCE
{
    MB_INTERFERENCE_KIND  kind = MB_INTERFERENCE_KIND::COLLISION;
    std::string           board_a, part_a;
    std::string           board_b, part_b;
    double                volume_mm3 = 0.0;    ///< Overlap volume (collisions)
    double                distance_mm = 0.0;   ///< Separation (clearance checks)
    std::array<double, 3> location{ 0, 0, 0 }; ///< Centre of the overlap, assembly coordinates
    TopoDS_Shape          overlap;             ///< The interference solid (assembly coordinates)
};

/**
 * Part-level interference check between every pair of boards: OCCT boolean common of the
 * transformed solids after a bounding-box broad phase.  The two connectors joined by a mate are
 * reported as MATED instead of as a collision.
 */
std::vector<MB_INTERFERENCE> MbCheckInterference(
        const MB_RESOLVED_ASSEMBLY& aResolved, const MB_ASSEMBLY& aAssembly,
        const std::function<const MB_BOARD_GEOMETRY&( const MB_RESOLVED_BOARD& )>& aGeometry );

/// Export the mated assembly as one STEP file (an assembly of the child board STEP files).
bool MbExportAssemblyStep( const MB_RESOLVED_ASSEMBLY& aResolved, const std::string& aName,
                           const std::filesystem::path& aOutput, MB_GEOMETRY_CACHE& aCache,
                           REPORTER* aReporter );

#endif // MULTIBOARD_ASSEMBLY_H
