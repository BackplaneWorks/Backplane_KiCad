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

#include "openems_settings.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <thread>

#ifndef _WIN32
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace OPENEMS
{

COMPUTE_BACKEND GLOBAL_SETTINGS::GetBackend() const
{
    if( backend < 0 || backend >= static_cast<int>( COMPUTE_BACKEND::COUNT ) )
        return COMPUTE_BACKEND::CPU_MULTI;

    return static_cast<COMPUTE_BACKEND>( backend );
}


BOUNDARY_TYPE GLOBAL_SETTINGS::GetBoundary() const
{
    if( boundaryType < 0 || boundaryType >= static_cast<int>( BOUNDARY_TYPE::COUNT ) )
        return BOUNDARY_TYPE::PML_8;

    return static_cast<BOUNDARY_TYPE>( boundaryType );
}


EXCITATION_TYPE GLOBAL_SETTINGS::GetExcitation() const
{
    if( excitationType < 0 || excitationType >= static_cast<int>( EXCITATION_TYPE::COUNT ) )
        return EXCITATION_TYPE::GAUSSIAN_PULSE;

    return static_cast<EXCITATION_TYPE>( excitationType );
}


MESH_DENSITY GLOBAL_SETTINGS::GetMeshDensity() const
{
    if( meshDensity < 0 || meshDensity >= static_cast<int>( MESH_DENSITY::COUNT ) )
        return MESH_DENSITY::MEDIUM;

    return static_cast<MESH_DENSITY>( meshDensity );
}


int GLOBAL_SETTINGS::GetEffectiveCpuThreads() const
{
    int hw = static_cast<int>( std::thread::hardware_concurrency() );

    if( hw <= 0 )
        hw = 4;

    if( cpuThreads <= 0 )
        return hw;

    return std::clamp( cpuThreads, 1, std::max( hw, 64 ) );
}


bool GLOBAL_SETTINGS::Validate( std::string& aErrorOut ) const
{
    if( fStartGHz < 0.0 )
    {
        aErrorOut = "Start frequency must be >= 0 GHz.";
        return false;
    }

    if( fStopGHz <= fStartGHz )
    {
        aErrorOut = "Stop frequency must be strictly greater than start frequency.";
        return false;
    }

    if( fStopGHz > 300.0 )
    {
        aErrorOut = "Stop frequency exceeds supported 300 GHz ceiling.";
        return false;
    }

    if( freqPoints < 5 || freqPoints > 4001 )
    {
        aErrorOut = "Frequency sweep points must be between 5 and 4001.";
        return false;
    }

    if( gradedMeshRatio < 1.05 || gradedMeshRatio > 3.0 )
    {
        aErrorOut = "Graded mesh ratio must be between 1.05 and 3.0.";
        return false;
    }

    if( customCellMm <= 0.005 || customCellMm > 20.0 )
    {
        aErrorOut = "Custom mesh cell size must be between 0.005 mm and 20 mm.";
        return false;
    }

    if( airboxPaddingMm < 0.2 || airboxPaddingMm > 100.0 )
    {
        aErrorOut = "Airbox padding must be between 0.2 mm and 100 mm.";
        return false;
    }

    if( endCriteriaDb >= -5.0 || endCriteriaDb < -120.0 )
    {
        aErrorOut = "Energy decay end criteria must be between -120 dB and -5 dB.";
        return false;
    }

    if( maxTimesteps < 100 || maxTimesteps > 500000 )
    {
        aErrorOut = "Maximum timesteps must be between 100 and 500000.";
        return false;
    }

    aErrorOut.clear();
    return true;
}


std::string PROJECT_SETUP::SidecarPathForBoard( const std::string& aBoardFilePath )
{
    if( aBoardFilePath.empty() )
        return {};

    fs::path p( aBoardFilePath );
    p.replace_extension( ".kicad_ems" );
    return p.string();
}


static nlohmann::json SerializeSolver( const GLOBAL_SETTINGS& aSolver )
{
    return nlohmann::json{
        { "backend", aSolver.backend },
        { "cpu_threads", aSolver.cpuThreads },
        { "gpu_device_index", aSolver.gpuDeviceIndex },
        { "gpu_auto_fallback", aSolver.gpuAutoFallback },
        { "openems_binary_path", aSolver.openEmsBinaryPath.ToStdString() },
        { "f_start_ghz", aSolver.fStartGHz },
        { "f_stop_ghz", aSolver.fStopGHz },
        { "freq_points", aSolver.freqPoints },
        { "excitation_type", aSolver.excitationType },
        { "mesh_density", aSolver.meshDensity },
        { "custom_cell_mm", aSolver.customCellMm },
        { "graded_mesh_ratio", aSolver.gradedMeshRatio },
        { "airbox_padding_mm", aSolver.airboxPaddingMm },
        { "boundary_type", aSolver.boundaryType },
        { "end_criteria_db", aSolver.endCriteriaDb },
        { "max_timesteps", aSolver.maxTimesteps },
        { "output_sparameters", aSolver.outputSParameters },
        { "output_touchstone", aSolver.outputTouchstone },
        { "output_field_dump", aSolver.outputFieldDump },
        { "output_csxcad_xml", aSolver.outputCsxXml }
    };
}


static void DeserializeSolver( const nlohmann::json& aJson, GLOBAL_SETTINGS& aSolver )
{
    if( !aJson.is_object() )
        return;

    aSolver.backend           = aJson.value( "backend", aSolver.backend );
    aSolver.cpuThreads        = aJson.value( "cpu_threads", aSolver.cpuThreads );
    aSolver.gpuDeviceIndex    = aJson.value( "gpu_device_index", aSolver.gpuDeviceIndex );
    aSolver.gpuAutoFallback   = aJson.value( "gpu_auto_fallback", aSolver.gpuAutoFallback );
    aSolver.openEmsBinaryPath = wxString::FromUTF8(
            aJson.value( "openems_binary_path", aSolver.openEmsBinaryPath.ToStdString() ) );
    aSolver.fStartGHz         = aJson.value( "f_start_ghz", aSolver.fStartGHz );
    aSolver.fStopGHz          = aJson.value( "f_stop_ghz", aSolver.fStopGHz );
    aSolver.freqPoints        = aJson.value( "freq_points", aSolver.freqPoints );
    aSolver.excitationType    = aJson.value( "excitation_type", aSolver.excitationType );
    aSolver.meshDensity       = aJson.value( "mesh_density", aSolver.meshDensity );
    aSolver.customCellMm      = aJson.value( "custom_cell_mm", aSolver.customCellMm );
    aSolver.gradedMeshRatio   = aJson.value( "graded_mesh_ratio", aSolver.gradedMeshRatio );
    aSolver.airboxPaddingMm   = aJson.value( "airbox_padding_mm", aSolver.airboxPaddingMm );
    aSolver.boundaryType      = aJson.value( "boundary_type", aSolver.boundaryType );
    aSolver.endCriteriaDb     = aJson.value( "end_criteria_db", aSolver.endCriteriaDb );
    aSolver.maxTimesteps      = aJson.value( "max_timesteps", aSolver.maxTimesteps );
    aSolver.outputSParameters = aJson.value( "output_sparameters", aSolver.outputSParameters );
    aSolver.outputTouchstone  = aJson.value( "output_touchstone", aSolver.outputTouchstone );
    aSolver.outputFieldDump   = aJson.value( "output_field_dump", aSolver.outputFieldDump );
    aSolver.outputCsxXml      = aJson.value( "output_csxcad_xml", aSolver.outputCsxXml );
}


bool PROJECT_SETUP::SaveToFile( const std::string& aFilePath, std::string* aErrorOut ) const
{
    try
    {
        nlohmann::json portsArr = nlohmann::json::array();

        for( const PORT_CONFIG& port : ports )
        {
            portsArr.push_back( nlohmann::json{
                { "id", port.id },
                { "name", port.name },
                { "type", static_cast<int>( port.type ) },
                { "x_mm", port.xMm },
                { "y_mm", port.yMm },
                { "width_mm", port.widthMm },
                { "length_mm", port.lengthMm },
                { "signal_layer", static_cast<int>( port.signalLayer ) },
                { "reference_layer", static_cast<int>( port.referenceLayer ) },
                { "impedance_ohm", port.impedanceOhm },
                { "active", port.active },
                { "net_name", port.netName },
                { "source_uuid", port.sourceUuid }
            } );
        }

        nlohmann::json root{
            { "schema_version", schemaVersion },
            { "scope", static_cast<int>( scope ) },
            { "selected_item_uuids", selectedItemUuids },
            { "selected_net_names", selectedNetNames },
            { "ports", portsArr },
            { "use_global_solver_settings", useGlobalSolverSettings },
            { "solver", SerializeSolver( solver ) },
            { "last_touchstone_path", lastTouchstonePath },
            { "last_csxcad_xml_path", lastCsxXmlPath }
        };

        std::ofstream ofs( aFilePath, std::ios::out | std::ios::trunc );

        if( !ofs.is_open() )
        {
            if( aErrorOut )
                *aErrorOut = "Cannot open file for writing: " + aFilePath;

            return false;
        }

        ofs << root.dump( 2 ) << '\n';
        return ofs.good();
    }
    catch( const std::exception& e )
    {
        if( aErrorOut )
            *aErrorOut = e.what();

        return false;
    }
}


bool PROJECT_SETUP::LoadFromFile( const std::string& aFilePath, std::string* aErrorOut )
{
    try
    {
        std::ifstream ifs( aFilePath );

        if( !ifs.is_open() )
        {
            if( aErrorOut )
                *aErrorOut = "Cannot open file for reading: " + aFilePath;

            return false;
        }

        nlohmann::json root;
        ifs >> root;

        schemaVersion = root.value( "schema_version", 1 );
        int scopeInt  = root.value( "scope", static_cast<int>( SIM_SCOPE::FULL_BOARD ) );

        if( scopeInt >= 0 && scopeInt < static_cast<int>( SIM_SCOPE::COUNT ) )
            scope = static_cast<SIM_SCOPE>( scopeInt );
        else
            scope = SIM_SCOPE::FULL_BOARD;

        selectedItemUuids.clear();

        if( root.contains( "selected_item_uuids" ) && root["selected_item_uuids"].is_array() )
        {
            for( const auto& item : root["selected_item_uuids"] )
            {
                if( item.is_string() )
                    selectedItemUuids.push_back( item.get<std::string>() );
            }
        }

        selectedNetNames.clear();

        if( root.contains( "selected_net_names" ) && root["selected_net_names"].is_array() )
        {
            for( const auto& item : root["selected_net_names"] )
            {
                if( item.is_string() )
                    selectedNetNames.push_back( item.get<std::string>() );
            }
        }

        ports.clear();

        if( root.contains( "ports" ) && root["ports"].is_array() )
        {
            for( const auto& jp : root["ports"] )
            {
                if( !jp.is_object() )
                    continue;

                PORT_CONFIG p;
                p.id       = jp.value( "id", static_cast<int>( ports.size() + 1 ) );
                p.name     = jp.value( "name", "Port " + std::to_string( p.id ) );
                int t      = jp.value( "type", 0 );
                p.type     = ( t == static_cast<int>( PORT_TYPE::MICROSTRIP ) )
                                     ? PORT_TYPE::MICROSTRIP
                                     : PORT_TYPE::LUMPED;
                p.xMm      = jp.value( "x_mm", 0.0 );
                p.yMm      = jp.value( "y_mm", 0.0 );
                p.widthMm  = jp.value( "width_mm", 0.5 );
                p.lengthMm = jp.value( "length_mm", 0.5 );
                p.signalLayer =
                        static_cast<PCB_LAYER_ID>( jp.value( "signal_layer", static_cast<int>( F_Cu ) ) );
                p.referenceLayer = static_cast<PCB_LAYER_ID>(
                        jp.value( "reference_layer", static_cast<int>( B_Cu ) ) );
                p.impedanceOhm = jp.value( "impedance_ohm", 50.0 );
                p.active       = jp.value( "active", false );
                p.netName      = jp.value( "net_name", std::string() );
                p.sourceUuid   = jp.value( "source_uuid", std::string() );
                ports.push_back( p );
            }
        }

        useGlobalSolverSettings = root.value( "use_global_solver_settings", true );

        if( root.contains( "solver" ) )
            DeserializeSolver( root["solver"], solver );

        lastTouchstonePath = root.value( "last_touchstone_path", std::string() );
        lastCsxXmlPath     = root.value( "last_csxcad_xml_path", std::string() );
        return true;
    }
    catch( const std::exception& e )
    {
        if( aErrorOut )
            *aErrorOut = e.what();

        return false;
    }
}


std::string BackendToString( COMPUTE_BACKEND aBackend )
{
    switch( aBackend )
    {
    case COMPUTE_BACKEND::CPU_SINGLE:       return "CPU (Single-thread)";
    case COMPUTE_BACKEND::CPU_MULTI:        return "CPU (Multi-thread)";
    case COMPUTE_BACKEND::GPU_OPENCL:       return "GPU Accelerated (OpenCL)";
    case COMPUTE_BACKEND::EXTERNAL_OPENEMS: return "External openEMS CLI";
    default:                                return "CPU (Multi-thread)";
    }
}


std::string BoundaryToCsxString( BOUNDARY_TYPE aBoundary )
{
    switch( aBoundary )
    {
    case BOUNDARY_TYPE::PML_8: return "PML_8";
    case BOUNDARY_TYPE::MUR:   return "MUR";
    case BOUNDARY_TYPE::PEC:   return "PEC";
    case BOUNDARY_TYPE::PMC:   return "PMC";
    default:                   return "PML_8";
    }
}


std::string ExcitationToString( EXCITATION_TYPE aExcitation )
{
    switch( aExcitation )
    {
    case EXCITATION_TYPE::GAUSSIAN_PULSE: return "Gaussian Pulse";
    case EXCITATION_TYPE::SINUSOIDAL:     return "Sinusoidal CW";
    case EXCITATION_TYPE::DIRAC:          return "Dirac Impulse";
    default:                              return "Gaussian Pulse";
    }
}


std::string ScopeToString( SIM_SCOPE aScope )
{
    switch( aScope )
    {
    case SIM_SCOPE::FULL_BOARD:     return "Full Board";
    case SIM_SCOPE::SELECTED_ITEMS: return "Selected PCB Items";
    case SIM_SCOPE::SELECTED_NETS:  return "Selected Nets";
    default:                        return "Full Board";
    }
}


std::string PortTypeToString( PORT_TYPE aType )
{
    switch( aType )
    {
    case PORT_TYPE::LUMPED:     return "Lumped";
    case PORT_TYPE::MICROSTRIP: return "Microstrip";
    default:                    return "Lumped";
    }
}


static bool IsExecutableFile( const fs::path& aPath )
{
    std::error_code ec;

    if( !fs::is_regular_file( aPath, ec ) )
        return false;

#ifdef _WIN32
    return true;
#else
    return ::access( aPath.c_str(), X_OK ) == 0;
#endif
}


std::string DetectExternalOpenEmsBinary()
{
    const char* envPath = std::getenv( "OPENEMS_BIN" );

    if( envPath && *envPath && IsExecutableFile( envPath ) )
        return envPath;

    const std::vector<std::string> candidates = {
        "/usr/bin/openEMS",
        "/usr/local/bin/openEMS",
        "/opt/openEMS/bin/openEMS"
    };

    for( const std::string& cand : candidates )
    {
        if( IsExecutableFile( cand ) )
            return cand;
    }

    const char* pathEnv = std::getenv( "PATH" );

    if( pathEnv )
    {
        std::stringstream ss( pathEnv );
        std::string       dir;
        char              sep =
#ifdef _WIN32
                ';';
#else
                ':';
#endif
        while( std::getline( ss, dir, sep ) )
        {
            if( dir.empty() )
                continue;

            fs::path p = fs::path( dir ) /
#ifdef _WIN32
                         "openEMS.exe";
#else
                         "openEMS";
#endif
            if( IsExecutableFile( p ) )
                return p.string();
        }
    }

    return {};
}

} // namespace OPENEMS
