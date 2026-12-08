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

#ifndef MULTIBOARD_MB_ASSEMBLY_SOLVER_H
#define MULTIBOARD_MB_ASSEMBLY_SOLVER_H

#include <multiboard/mb_discovery.h>
#include <multiboard/mb_types.h>

#include <array>
#include <string>
#include <vector>

namespace MULTIBOARD
{

/// Apply a 3D XYZ Euler rotation (degrees) to a 3D point.
APIEXPORT std::array<double, 3> RotatePointXYZ( const std::array<double, 3>& aPt,
                                                const std::array<double, 3>& aRotDeg );

/// Transform a board-local 3D point into assembly world coordinates.
APIEXPORT std::array<double, 3> TransformPoint( const std::array<double, 3>& aPt,
                                                const MB_TRANSFORM_3D&       aXform );

/// Resolve all connector-to-connector mates in aAssembly, updating the 3D transforms
/// of mated child board instances using the real connector positions in their .kicad_pcb files.
/// Returns true if all mates resolved cleanly, false on error (aErrors populated).
APIEXPORT bool ResolveConnectorMates( MB_ASSEMBLY& aAssembly, std::vector<std::string>& aErrors );

/// Check 3D interference/collisions between all board substrates and components across
/// different board instances in aAssembly.
APIEXPORT std::vector<MB_COLLISION_INFO> CheckAssemblyInterferences( const MB_ASSEMBLY& aAssembly,
                                                                     double aMinClearanceMm = 0.0 );

struct MB_PAD_ALIGNMENT_RESULT
{
    std::string mate_id;
    std::string from_pin;
    std::string to_pin;
    double      lateral_error_mm = 0.0;
    double      z_gap_mm = 0.0;
    bool        aligned = true;
};

/// Verify physical 3D pad-to-pad alignment for every mated connector pair.
APIEXPORT std::vector<MB_PAD_ALIGNMENT_RESULT> VerifyMatedPinAlignment(
        const MB_SCHEMATIC& aSchematic, const MB_ASSEMBLY& aAssembly,
        double aToleranceMm = 0.25 );

/// Convert an MB_ASSEMBLY (with resolved transforms) into an ASSEMBLY_MANIFEST JSON string
/// compatible with pcbnew/assembly/ASSEMBLY_EXPORTER for real OCCT STEP export & solid checks.
APIEXPORT std::string ToAssemblyManifestJson( const MB_ASSEMBLY& aAssembly );

} // namespace MULTIBOARD

#endif // MULTIBOARD_MB_ASSEMBLY_SOLVER_H
