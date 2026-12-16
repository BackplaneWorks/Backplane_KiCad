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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#ifndef EXPORT_COPPER_JSON_H
#define EXPORT_COPPER_JSON_H

#include <layer_ids.h>
#include <lseq.h>
#include <lset.h>
#include <nlohmann/json.hpp>
#include <vector>
#include <wx/string.h>

class BOARD;
class REPORTER;

struct COPPER_JSON_EXPORT_PARAMS
{
    /// Copper layers to export. Empty means all enabled copper layers on the board.
    LSEQ layers;

    /// Exact net names to include. Empty means all nets (including unconnected copper).
    std::vector<wxString> nets;

    /// If true, boolean-union overlapping shapes per (layer, net) and subtract drill holes.
    bool mergePolygons = true;

    /// Arc/circle linearization tolerance in mm.
    double maxErrorMm = 0.01;
};

/**
 * Export copper polygons (per layer and net), via barrels, board outline, and stackup Z-heights
 * into a structured JSON object suitable for EM / field simulation (e.g. openEMS).
 */
bool ExportCopperJson( BOARD& aBoard, const COPPER_JSON_EXPORT_PARAMS& aParams,
                       nlohmann::json& aOutJson, REPORTER* aReporter = nullptr );

/**
 * Export copper polygons and stackup Z-heights directly to a JSON file on disk.
 */
bool ExportCopperJsonToFile( BOARD& aBoard, const COPPER_JSON_EXPORT_PARAMS& aParams,
                             const wxString& aOutputPath, REPORTER* aReporter = nullptr );

#endif // EXPORT_COPPER_JSON_H
