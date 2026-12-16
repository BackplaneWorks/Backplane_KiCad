/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#include "openems_settings.h"

#include <layer_ids.h>

#include <string>
#include <utility>
#include <vector>

class BOARD;
class EDA_ITEM;

namespace OPENEMS
{

struct STACKUP_LAYER
{
    enum class KIND
    {
        COPPER,
        DIELECTRIC,
        SOLDERMASK
    };

    KIND         kind         = KIND::DIELECTRIC;
    PCB_LAYER_ID layerId      = UNDEFINED_LAYER;
    std::string  name;
    std::string  material;
    double       thicknessMm  = 0.035;
    double       epsilonR     = 4.5;
    double       lossTangent  = 0.02;
    double       zBottomMm    = 0.0; // Bottom elevation in mm (z=0 at bottom of board)
    double       zTopMm       = 0.0; // Top elevation in mm
};

struct COPPER_SEGMENT
{
    PCB_LAYER_ID layer      = F_Cu;
    double       x0Mm       = 0.0;
    double       y0Mm       = 0.0;
    double       x1Mm       = 0.0;
    double       y1Mm       = 0.0;
    double       widthMm    = 0.25;
    std::string  netName;
    std::string  uuid;
};

struct COPPER_VIA
{
    double       xMm         = 0.0;
    double       yMm         = 0.0;
    double       diameterMm  = 0.6;
    double       drillMm     = 0.3;
    PCB_LAYER_ID topLayer    = F_Cu;
    PCB_LAYER_ID bottomLayer = B_Cu;
    std::string  netName;
    std::string  uuid;
};

struct COPPER_PAD
{
    double       xMm         = 0.0;
    double       yMm         = 0.0;
    double       sizeXMm     = 1.0;
    double       sizeYMm     = 1.0;
    double       angleDeg    = 0.0;
    bool         isRound     = false;
    bool         isThrough   = false;
    double       drillMm     = 0.0;
    PCB_LAYER_ID layer       = F_Cu;
    std::string  footprintRef;
    std::string  padNumber;
    std::string  netName;
    std::string  uuid;
};

struct COPPER_POLY
{
    PCB_LAYER_ID                         layer = F_Cu;
    std::vector<std::pair<double,double>> verticesMm; // closed polygon ring in mm
    std::string                          netName;
    std::string                          uuid;
};

struct EXTRACTED_ITEM_SUMMARY
{
    std::string type;
    std::string label;
    std::string layer;
    std::string netName;
    std::string uuid;
};

struct RECTILINEAR_MESH
{
    std::vector<double> xLinesMm;
    std::vector<double> yLinesMm;
    std::vector<double> zLinesMm;

    int    Nx() const { return static_cast<int>( xLinesMm.size() ); }
    int    Ny() const { return static_cast<int>( yLinesMm.size() ); }
    int    Nz() const { return static_cast<int>( zLinesMm.size() ); }
    size_t TotalCells() const
    {
        return static_cast<size_t>( Nx() ) * Ny() * Nz();
    }
};

struct BOARD_EM_MODEL
{
    std::string                         boardName;
    SIM_SCOPE                           scope = SIM_SCOPE::FULL_BOARD;

    // Physical bounding box of extracted geometry (mm, KiCad Y negated to standard +Y up)
    double                              xMinMm = 0.0;
    double                              xMaxMm = 10.0;
    double                              yMinMm = 0.0;
    double                              yMaxMm = 10.0;
    double                              zMinMm = 0.0;
    double                              zMaxMm = 1.6;

    std::vector<STACKUP_LAYER>          stackup;
    std::vector<COPPER_SEGMENT>         segments;
    std::vector<COPPER_VIA>             vias;
    std::vector<COPPER_PAD>             pads;
    std::vector<COPPER_POLY>            polygons;
    std::vector<PORT_CONFIG>            ports;
    std::vector<EXTRACTED_ITEM_SUMMARY> itemSummaries;

    RECTILINEAR_MESH                    mesh;

    const STACKUP_LAYER* FindCopperLayer( PCB_LAYER_ID aLayer ) const;
    double               GetCopperLayerZMidMm( PCB_LAYER_ID aLayer ) const;
};

/**
 * Extract stackup, copper geometry, dielectric substrates, and bounding box from a KiCad BOARD.
 *
 * @param aBoard          Source KiCad BOARD.
 * @param aSetup          Project EM setup (scope, selected UUIDs/nets, existing ports).
 * @param aSolverSettings Solver settings (mesh density, graded ratio, airbox, frequency).
 * @param aLiveSelection  Optional live PCB selection items (used when scope == SELECTED_ITEMS).
 * @param aModelOut       Output extracted model + graded Yee mesh.
 * @param aErrorOut       Optional error message on failure.
 */
bool ExtractBoardEmModel( const BOARD* aBoard, const PROJECT_SETUP& aSetup,
                          const GLOBAL_SETTINGS& aSolverSettings,
                          const std::vector<const EDA_ITEM*>& aLiveSelection,
                          BOARD_EM_MODEL& aModelOut, std::string* aErrorOut = nullptr );

/**
 * Suggest 50-ohm lumped ports automatically from extracted signal tracks / pads.
 */
std::vector<PORT_CONFIG> AutoDetectPorts( const BOARD_EM_MODEL& aModel );

/**
 * Build a graded non-uniform rectilinear mesh matching openEMS SmoothMeshLines conventions.
 */
void BuildGradedMesh( BOARD_EM_MODEL& aModel, const GLOBAL_SETTINGS& aSolverSettings );

} // namespace OPENEMS
