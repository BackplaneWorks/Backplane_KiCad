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

#include "command_multiboard.h"

#include <cli/exit_codes.h>
#include <kiway.h>

#include <wx/crt.h>
#include <wx/filename.h>

#define ARG_FORMAT "--format"
#define ARG_UPDATE "--update-children"
#define ARG_APPLY "--apply"
#define ARG_EXIT_CODE_VIOLATIONS "--exit-code-violations"
#define ARG_WIDTH "--width"
#define ARG_HEIGHT "--height"
#define ARG_YAW "--yaw"
#define ARG_PITCH "--pitch"


CLI::MULTIBOARD_ACTION_COMMAND::MULTIBOARD_ACTION_COMMAND( const std::string& aName,
                                                           const std::string& aDescription,
                                                           JOB_MULTIBOARD::ACTION aAction ) :
        COMMAND( aName ),
        m_action( aAction )
{
    const bool needsOutput = aAction == JOB_MULTIBOARD::ACTION::STEP
                             || aAction == JOB_MULTIBOARD::ACTION::RENDER;

    addCommonArgs( true, true, IO_TYPE::FILE, IO_TYPE::FILE );
    m_argParser.add_description( aDescription );

    if( aAction == JOB_MULTIBOARD::ACTION::ERC )
    {
        m_argParser.add_argument( ARG_FORMAT )
                .default_value( std::string( "report" ) )
                .help( UTF8STDSTR( _( "Report format: report or json" ) ) )
                .metavar( "FORMAT" );

        m_argParser.add_argument( ARG_EXIT_CODE_VIOLATIONS )
                .help( UTF8STDSTR( _( "Return a nonzero exit code if ERC errors exist" ) ) )
                .flag();
    }

    if( aAction == JOB_MULTIBOARD::ACTION::ECO )
    {
        m_argParser.add_argument( ARG_UPDATE )
                .help( UTF8STDSTR( _( "Plan Update Child Boards (system -> boards) instead of "
                                      "Import Changes (boards -> system)" ) ) )
                .flag();

        m_argParser.add_argument( ARG_APPLY )
                .help( UTF8STDSTR( _( "Apply the planned changes (default: preview only)" ) ) )
                .flag();
    }

    if( aAction == JOB_MULTIBOARD::ACTION::RENDER )
    {
        m_argParser.add_argument( ARG_WIDTH ).default_value( 1600 ).scan<'i', int>().metavar( "PX" );
        m_argParser.add_argument( ARG_HEIGHT ).default_value( 1000 ).scan<'i', int>().metavar( "PX" );
        m_argParser.add_argument( ARG_YAW ).default_value( -50.0 ).scan<'g', double>().metavar( "DEG" );
        m_argParser.add_argument( ARG_PITCH ).default_value( 28.0 ).scan<'g', double>().metavar( "DEG" );
    }

    (void) needsOutput;
}


int CLI::MULTIBOARD_ACTION_COMMAND::doPerform( KIWAY& aKiway )
{
    JOB_MULTIBOARD job;
    job.action = m_action;
    job.filename = m_argInput;
    job.output = m_argOutput;

    if( !wxFileName::FileExists( job.filename ) )
    {
        wxFprintf( stderr, _( "Multi-board file does not exist or is not accessible\n" ) );
        return EXIT_CODES::ERR_INVALID_INPUT_FILE;
    }

    if( ( m_action == JOB_MULTIBOARD::ACTION::STEP || m_action == JOB_MULTIBOARD::ACTION::RENDER )
        && job.output.IsEmpty() )
    {
        wxFprintf( stderr, _( "An output file is required (--output)\n" ) );
        return EXIT_CODES::ERR_ARGS;
    }

    if( m_action == JOB_MULTIBOARD::ACTION::ERC )
    {
        job.format = wxString::FromUTF8( m_argParser.get<std::string>( ARG_FORMAT ) );
        job.exitCodeViolations = m_argParser.get<bool>( ARG_EXIT_CODE_VIOLATIONS );

        if( job.format != wxT( "report" ) && job.format != wxT( "json" ) )
        {
            wxFprintf( stderr, _( "Invalid report format\n" ) );
            return EXIT_CODES::ERR_ARGS;
        }
    }

    if( m_action == JOB_MULTIBOARD::ACTION::ECO )
    {
        job.ecoUpdateChildren = m_argParser.get<bool>( ARG_UPDATE );
        job.apply = m_argParser.get<bool>( ARG_APPLY );
    }

    if( m_action == JOB_MULTIBOARD::ACTION::RENDER )
    {
        job.width = m_argParser.get<int>( ARG_WIDTH );
        job.height = m_argParser.get<int>( ARG_HEIGHT );
        job.yaw = m_argParser.get<double>( ARG_YAW );
        job.pitch = m_argParser.get<double>( ARG_PITCH );
    }

    job.SetConfiguredOutputPath( job.output );
    return aKiway.ProcessJob( KIWAY::FACE_PCB, &job );
}
