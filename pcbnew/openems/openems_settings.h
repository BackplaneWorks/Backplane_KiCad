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

#include <layer_ids.h>
#include <wx/string.h>

#include <cstdint>
#include <string>
#include <vector>

namespace OPENEMS
{

enum class COMPUTE_BACKEND : int
{
    CPU_SINGLE       = 0,
    CPU_MULTI        = 1,
    GPU_OPENCL       = 2,
    EXTERNAL_OPENEMS = 3,
    COUNT            = 4
};

enum class BOUNDARY_TYPE : int
{
    PML_8 = 0,
    MUR   = 1,
    PEC   = 2,
    PMC   = 3,
    COUNT = 4
};

enum class EXCITATION_TYPE : int
{
    GAUSSIAN_PULSE = 0,
    SINUSOIDAL     = 1,
    DIRAC          = 2,
    COUNT          = 3
};

enum class MESH_DENSITY : int
{
    COARSE = 0, // lambda / 10
    MEDIUM = 1, // lambda / 20
    FINE   = 2, // lambda / 30
    CUSTOM = 3,
    COUNT  = 4
};

enum class SIM_SCOPE : int
{
    FULL_BOARD     = 0,
    SELECTED_ITEMS = 1,
    SELECTED_NETS  = 2,
    COUNT          = 3
};

enum class PORT_TYPE : int
{
    LUMPED     = 0,
    MICROSTRIP = 1,
    COUNT      = 2
};

struct PORT_CONFIG
{
    int          id             = 1;
    std::string  name           = "Port 1";
    PORT_TYPE    type           = PORT_TYPE::LUMPED;
    double       xMm            = 0.0;
    double       yMm            = 0.0;
    double       widthMm        = 0.5;
    double       lengthMm       = 0.5;
    PCB_LAYER_ID signalLayer    = F_Cu;
    PCB_LAYER_ID referenceLayer = B_Cu;
    double       impedanceOhm   = 50.0;
    bool         active         = true;
    std::string  netName;
    std::string  sourceUuid;
};

/**
 * Application-wide openEMS / EM simulator settings stored in PCBNEW_SETTINGS.
 */
struct GLOBAL_SETTINGS
{
    int         backend            = static_cast<int>( COMPUTE_BACKEND::GPU_OPENCL );
    int         cpuThreads         = 0; // 0 = auto (hardware concurrency)
    int         gpuDeviceIndex     = 0;
    bool        gpuAutoFallback    = true;
    wxString    openEmsBinaryPath;

    double      fStartGHz          = 0.1;
    double      fStopGHz           = 10.0;
    int         freqPoints         = 201;
    int         excitationType     = static_cast<int>( EXCITATION_TYPE::GAUSSIAN_PULSE );
    int         meshDensity        = static_cast<int>( MESH_DENSITY::MEDIUM );
    double      customCellMm       = 0.25;
    double      gradedMeshRatio    = 1.4;
    double      airboxPaddingMm    = 3.0;
    int         boundaryType       = static_cast<int>( BOUNDARY_TYPE::PML_8 );
    double      endCriteriaDb      = -40.0;
    int         maxTimesteps       = 4000;

    bool        outputSParameters  = true;
    bool        outputTouchstone   = true;
    bool        outputFieldDump    = true;
    bool        outputCsxXml       = true;

    COMPUTE_BACKEND GetBackend() const;
    BOUNDARY_TYPE   GetBoundary() const;
    EXCITATION_TYPE GetExcitation() const;
    MESH_DENSITY    GetMeshDensity() const;
    int             GetEffectiveCpuThreads() const;

    bool Validate( std::string& aErrorOut ) const;
};

/**
 * Per-board EM simulation setup persisted in a sidecar <board>.kicad_ems JSON file.
 */
struct PROJECT_SETUP
{
    int                      schemaVersion = 1;
    SIM_SCOPE                scope         = SIM_SCOPE::FULL_BOARD;
    std::vector<std::string> selectedItemUuids;
    std::vector<std::string> selectedNetNames;
    std::vector<PORT_CONFIG> ports;

    bool                     useGlobalSolverSettings = true;
    GLOBAL_SETTINGS          solver;

    std::string              lastTouchstonePath;
    std::string              lastCsxXmlPath;

    static std::string SidecarPathForBoard( const std::string& aBoardFilePath );

    bool SaveToFile( const std::string& aFilePath, std::string* aErrorOut = nullptr ) const;
    bool LoadFromFile( const std::string& aFilePath, std::string* aErrorOut = nullptr );
};

std::string BackendToString( COMPUTE_BACKEND aBackend );
std::string BoundaryToCsxString( BOUNDARY_TYPE aBoundary );
std::string ExcitationToString( EXCITATION_TYPE aExcitation );
std::string ScopeToString( SIM_SCOPE aScope );
std::string PortTypeToString( PORT_TYPE aType );

/**
 * Search PATH and common installation directories for an external openEMS binary.
 * Returns empty string if not found.
 */
std::string DetectExternalOpenEmsBinary();

} // namespace OPENEMS
