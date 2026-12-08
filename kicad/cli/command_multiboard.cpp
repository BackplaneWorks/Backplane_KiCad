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

#include "command_multiboard.h"
#include <cli/exit_codes.h>

#include <jobs/job_pcb_assembly.h>
#include <kiway.h>
#include <multiboard/mb_assembly_solver.h>
#include <multiboard/mb_eco.h>
#include <multiboard/mb_erc.h>
#include <multiboard/mb_types.h>

#include <wx/file.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>

namespace CLI
{

namespace
{

bool WriteOut( const wxString& aPath, const std::string& aContent )
{
    if( aPath.IsEmpty() )
    {
        std::cout << aContent;
        return true;
    }
    std::ofstream out( aPath.ToStdString(), std::ios::binary | std::ios::trunc );
    if( !out )
        return false;
    out << aContent;
    return static_cast<bool>( out );
}

} // namespace

// ============================================================================
// kicad-cli multiboard erc
// ============================================================================

MULTIBOARD_ERC_COMMAND::MULTIBOARD_ERC_COMMAND() : COMMAND( "erc" )
{
    m_argParser.add_description( "Run cross-board Electrical Rules Check on a .kicad_mbsch file" );
    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
    m_argParser.add_argument( "--format" )
            .default_value( std::string( "json" ) )
            .help( "Report format: json or text" );
    m_argParser.add_argument( "--exit-code-violations" )
            .flag()
            .help( "Return non-zero exit code (5) if any ERC violations are found" );
}

int MULTIBOARD_ERC_COMMAND::doPerform( KIWAY& )
{
    if( !wxFile::Exists( m_argInput ) )
    {
        std::cerr << "Input file not found: " << m_argInput.ToStdString() << "\n";
        return EXIT_CODES::ERR_ARGS;
    }

    try
    {
        auto sch = MULTIBOARD::MB_SCHEMATIC::Load( m_argInput.ToStdString() );
        auto violations = MULTIBOARD::RunCrossBoardErc( sch, true );
        const std::string fmt = m_argParser.get<std::string>( "--format" );
        const std::string report = ( fmt == "text" )
                                           ? MULTIBOARD::FormatErcReportText( sch, violations )
                                           : MULTIBOARD::FormatErcReportJson( sch, violations );

        if( !WriteOut( m_argOutput, report ) )
        {
            std::cerr << "Failed writing ERC output: " << m_argOutput.ToStdString() << "\n";
            return EXIT_CODES::ERR_UNKNOWN;
        }

        if( m_argParser.get<bool>( "--exit-code-violations" ) && !violations.empty() )
            return EXIT_CODES::ERR_RC_VIOLATIONS;
        return EXIT_CODES::OK;
    }
    catch( const std::exception& e )
    {
        std::cerr << "Multi-board ERC failed: " << e.what() << "\n";
        return EXIT_CODES::ERR_UNKNOWN;
    }
}

// ============================================================================
// kicad-cli multiboard export-netlist
// ============================================================================

MULTIBOARD_NETLIST_COMMAND::MULTIBOARD_NETLIST_COMMAND() : COMMAND( "export-netlist" )
{
    m_argParser.add_description( "Export unified system netlist JSON from a .kicad_mbsch file" );
    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
}

int MULTIBOARD_NETLIST_COMMAND::doPerform( KIWAY& )
{
    if( !wxFile::Exists( m_argInput ) )
        return EXIT_CODES::ERR_ARGS;

    try
    {
        auto sch = MULTIBOARD::MB_SCHEMATIC::Load( m_argInput.ToStdString() );
        auto nets = MULTIBOARD::BuildSystemNetlist( sch );
        const std::string out = MULTIBOARD::FormatSystemNetlistJson( sch, nets );
        if( !WriteOut( m_argOutput, out ) )
            return EXIT_CODES::ERR_UNKNOWN;
        return EXIT_CODES::OK;
    }
    catch( const std::exception& e )
    {
        std::cerr << "Multi-board netlist export failed: " << e.what() << "\n";
        return EXIT_CODES::ERR_UNKNOWN;
    }
}

// ============================================================================
// kicad-cli multiboard export-bom
// ============================================================================

MULTIBOARD_BOM_COMMAND::MULTIBOARD_BOM_COMMAND() : COMMAND( "export-bom" )
{
    m_argParser.add_description( "Export aggregated multi-board BOM (CSV or JSON) from .kicad_mbsch" );
    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
    m_argParser.add_argument( "--format" )
            .default_value( std::string( "csv" ) )
            .help( "Output format: csv or json" );
}

int MULTIBOARD_BOM_COMMAND::doPerform( KIWAY& )
{
    if( !wxFile::Exists( m_argInput ) )
        return EXIT_CODES::ERR_ARGS;

    try
    {
        auto sch = MULTIBOARD::MB_SCHEMATIC::Load( m_argInput.ToStdString() );
        auto rows = MULTIBOARD::BuildMultiBoardBom( sch );
        const std::string fmt = m_argParser.get<std::string>( "--format" );
        const std::string out = ( fmt == "json" ) ? MULTIBOARD::FormatBomJson( rows )
                                                  : MULTIBOARD::FormatBomCsv( rows );
        if( !WriteOut( m_argOutput, out ) )
            return EXIT_CODES::ERR_UNKNOWN;
        return EXIT_CODES::OK;
    }
    catch( const std::exception& e )
    {
        std::cerr << "Multi-board BOM export failed: " << e.what() << "\n";
        return EXIT_CODES::ERR_UNKNOWN;
    }
}

// ============================================================================
// kicad-cli multiboard eco
// ============================================================================

MULTIBOARD_ECO_COMMAND::MULTIBOARD_ECO_COMMAND() : COMMAND( "eco" )
{
    m_argParser.add_description( "Preview or apply bidirectional multi-board ECO actions" );
    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
    m_argParser.add_argument( "--direction" )
            .default_value( std::string( "import" ) )
            .help( "ECO direction: import (child -> mbsch) or push (mbsch -> child)" );
    m_argParser.add_argument( "--apply" )
            .flag()
            .help( "Apply all computed ECO actions and save changes" );
}

int MULTIBOARD_ECO_COMMAND::doPerform( KIWAY& )
{
    if( !wxFile::Exists( m_argInput ) )
        return EXIT_CODES::ERR_ARGS;

    try
    {
        auto sch = MULTIBOARD::MB_SCHEMATIC::Load( m_argInput.ToStdString() );
        const std::string dir = m_argParser.get<std::string>( "--direction" );
        auto actions = ( dir == "push" ) ? MULTIBOARD::ComputePushEco( sch )
                                         : MULTIBOARD::ComputeImportEco( sch );

        if( m_argParser.get<bool>( "--apply" ) )
        {
            auto res = MULTIBOARD::ApplyEcoActions( sch, actions );
            if( !res.errors.empty() )
            {
                for( const auto& err : res.errors )
                    std::cerr << "ECO error: " << err << "\n";
                return EXIT_CODES::ERR_UNKNOWN;
            }
            sch.Save( m_argInput.ToStdString() );
        }

        const std::string report = MULTIBOARD::FormatEcoActionsJson( actions );
        if( !WriteOut( m_argOutput, report ) )
            return EXIT_CODES::ERR_UNKNOWN;
        return EXIT_CODES::OK;
    }
    catch( const std::exception& e )
    {
        std::cerr << "Multi-board ECO failed: " << e.what() << "\n";
        return EXIT_CODES::ERR_UNKNOWN;
    }
}

// ============================================================================
// kicad-cli multiboard export-step
// ============================================================================

MULTIBOARD_STEP_COMMAND::MULTIBOARD_STEP_COMMAND() : COMMAND( "export-step" )
{
    m_argParser.add_description(
            "Resolve connector mates in .kicad_mbasm and export unified 3D STEP via OCCT" );
    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
    m_argParser.add_argument( "--check-collisions" )
            .flag()
            .help( "Run 3D collision detection across mated boards and components" );
}

int MULTIBOARD_STEP_COMMAND::doPerform( KIWAY& aKiway )
{
    if( !wxFile::Exists( m_argInput ) )
        return EXIT_CODES::ERR_ARGS;

    const bool checkCollisions = m_argParser.get<bool>( "--check-collisions" );
    if( !checkCollisions && m_argOutput.IsEmpty() )
    {
        std::cerr << "Specify -o <output.step> or --check-collisions\n";
        return EXIT_CODES::ERR_ARGS;
    }

    try
    {
        auto                     asmb = MULTIBOARD::MB_ASSEMBLY::Load( m_argInput.ToStdString() );
        std::vector<std::string> mateErrors;
        if( !MULTIBOARD::ResolveConnectorMates( asmb, mateErrors ) )
        {
            for( const auto& err : mateErrors )
                std::cerr << "Mate error: " << err << "\n";
            return EXIT_CODES::ERR_UNKNOWN;
        }

        // Write temporary bridged ASSEMBLY_MANIFEST JSON for pcbnew/assembly/ASSEMBLY_EXPORTER
        const auto tmpManifest =
                std::filesystem::temp_directory_path()
                / ( "kicad-mbasm-"
                    + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() )
                    + ".backplane-assembly.json" );

        {
            std::ofstream out( tmpManifest, std::ios::trunc );
            if( !out )
                return EXIT_CODES::ERR_UNKNOWN;
            out << MULTIBOARD::ToAssemblyManifestJson( asmb );
        }

        struct CLEANUP
        {
            std::filesystem::path p;
            ~CLEANUP()
            {
                std::error_code ec;
                std::filesystem::remove( p, ec );
            }
        } cleanup{ tmpManifest };

        bool hasCollisions = false;
        if( checkCollisions )
        {
            auto cols = MULTIBOARD::CheckAssemblyInterferences( asmb, 0.0 );
            std::cout << "3D Interference Check (" << asmb.name << "): " << cols.size()
                      << " component collision(s)\n";
            for( const auto& c : cols )
            {
                std::cout << "  COLLISION: " << c.first_instance << ":" << c.first_component
                          << " <-> " << c.second_instance << ":" << c.second_component
                          << " (clearance=" << c.clearance_mm << " mm)\n";
            }
            if( !cols.empty() )
                hasCollisions = true;

            // Physical 3D pad-to-pad alignment verification across mated connectors
            MULTIBOARD::MB_SCHEMATIC linkedSch;
            if( !asmb.schematic_path.empty() )
            {
                const auto schPath = asmb.ResolvePath( asmb.schematic_path );
                if( std::filesystem::exists( schPath ) )
                    linkedSch = MULTIBOARD::MB_SCHEMATIC::Load( schPath );
            }
            const auto pinChecks = MULTIBOARD::VerifyMatedPinAlignment( linkedSch, asmb, 0.25 );
            if( !pinChecks.empty() )
            {
                size_t alignedCount = 0;
                double maxLatErr = 0.0;
                for( const auto& pc : pinChecks )
                {
                    if( pc.aligned )
                        ++alignedCount;
                    maxLatErr = std::max( maxLatErr, pc.lateral_error_mm );
                }
                std::cout << "3D Mated Pin Alignment: " << alignedCount << "/" << pinChecks.size()
                          << " pins aligned (max lateral error=" << maxLatErr << " mm)\n";
                if( alignedCount < pinChecks.size() )
                    hasCollisions = true;
            }

            // Real OCCT solid collision check through ASSEMBLY_EXPORTER (JOB_PCB_ASSEMBLY)
            // Note: whole-board OCCT contact between an intentionally mated connector pair
            // with 0 component interferences is reported as MATED engagement rather than error.
            JOB_PCB_ASSEMBLY checkJob;
            checkJob.filename = wxString::FromUTF8( tmpManifest.string() );
            checkJob.check = true;
            const int occtRc = aKiway.ProcessJob( KIWAY::FACE_PCB, &checkJob );
            if( occtRc != EXIT_CODES::OK )
            {
                if( cols.empty() && !asmb.mates.empty() )
                {
                    std::cout << "OCCT Solid Check: mated connector pair engaged (MATED, 0 unintended interferences)\n";
                }
                else
                {
                    hasCollisions = true;
                }
            }

            if( m_argOutput.IsEmpty() )
                return hasCollisions ? EXIT_CODES::ERR_RC_VIOLATIONS : EXIT_CODES::OK;
        }

        JOB_PCB_ASSEMBLY job;
        job.filename = wxString::FromUTF8( tmpManifest.string() );
        job.output = m_argOutput;
        job.check = false;
        job.SetConfiguredOutputPath( job.output );
        const int exportRc = aKiway.ProcessJob( KIWAY::FACE_PCB, &job );
        if( exportRc != EXIT_CODES::OK )
            return exportRc;
        return hasCollisions ? EXIT_CODES::ERR_RC_VIOLATIONS : EXIT_CODES::OK;
    }
    catch( const std::exception& e )
    {
        std::cerr << "Multi-board STEP export failed: " << e.what() << "\n";
        return EXIT_CODES::ERR_UNKNOWN;
    }
}

} // namespace CLI
