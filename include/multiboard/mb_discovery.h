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

#ifndef MULTIBOARD_MB_DISCOVERY_H
#define MULTIBOARD_MB_DISCOVERY_H

#include <multiboard/mb_types.h>

#include <filesystem>
#include <string>
#include <vector>

namespace MULTIBOARD
{

struct MB_COMPONENT_3D
{
    std::string reference;
    std::string value;
    std::string footprint;
    std::string side = "top"; // "top" or "bottom"
    double      x_mm = 0.0;
    double      y_mm = 0.0;
    double      rot_deg = 0.0;
    double      width_mm = 4.0;
    double      depth_mm = 4.0;
    double      height_mm = 2.0;
    bool                  is_connector = false;
    int                   pin_count = 0;
    std::string           model_path;
    std::array<double, 3> model_offset_mm{ 0.0, 0.0, 0.0 };
    std::array<double, 3> model_rotate_deg{ 0.0, 0.0, 0.0 };
};

struct MB_PCB_GEOMETRY
{
    double                       min_x_mm = 0.0;
    double                       min_y_mm = 0.0;
    double                       max_x_mm = 80.0;
    double                       max_y_mm = 50.0;
    double                       thickness_mm = 1.6;
    bool                         valid = false;
    std::vector<MB_COMPONENT_3D> components;
};

/// Compute a deterministic hex content hash of a child project's PCB/SCH files.
APIEXPORT std::string ComputeChildSourceHash( const std::filesystem::path& aPcbPath,
                                              const std::filesystem::path& aSchPath = {} );

/// Resolve sibling .kicad_pro, .kicad_sch, .kicad_pcb paths given any one of them.
APIEXPORT void ResolveChildProjectPaths( const std::filesystem::path& aAnyChildFile,
                                         std::filesystem::path&       aOutPro,
                                         std::filesystem::path&       aOutSch,
                                         std::filesystem::path&       aOutPcb );

/// Discover all board entries (connectors, pins, nets, positions) and board dimensions
/// from a real child KiCad project (.kicad_pcb and/or .kicad_sch).
APIEXPORT MB_MODULE DiscoverChildModule( const std::filesystem::path& aAnyChildFile,
                                         const std::filesystem::path& aBaseDir = {},
                                         const std::string&           aModuleIdOverride = {} );

/// Extract board outline, thickness, and all 3D component bounding boxes from a real .kicad_pcb.
APIEXPORT MB_PCB_GEOMETRY ExtractPcbGeometry( const std::filesystem::path& aPcbPath );

/// Auto-create initial pin mappings between two board entries (1:1 by pin number order).
APIEXPORT std::vector<MB_PIN_MAPPING> AutoMapEntryPins( const MB_BOARD_ENTRY& aFrom,
                                                        const MB_BOARD_ENTRY& aTo );

} // namespace MULTIBOARD

#endif // MULTIBOARD_MB_DISCOVERY_H
