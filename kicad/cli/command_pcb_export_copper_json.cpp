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

#include "command_pcb_export_copper_json.h"

#include <cli/exit_codes.h>
#include <jobs/job_export_pcb_copper_json.h>
#include <string_utils.h>
#include <wx/crt.h>

#define ARG_NETS "--nets"
#define ARG_NO_MERGE "--no-merge"
#define ARG_MAX_ERROR_MM "--max-error-mm"

CLI::PCB_EXPORT_COPPER_JSON_COMMAND::PCB_EXPORT_COPPER_JSON_COMMAND() :
        PCB_EXPORT_BASE_COMMAND( "copper-json", IO_TYPE::FILE, IO_TYPE::FILE )
{
    m_argParser.add_description( UTF8STDSTR(
            _( "Export merged copper polygons and stackup Z-heights as JSON for field simulation" ) ) );

    addLayerArg();

    m_argParser.add_argument( ARG_NETS )
            .default_value( std::string() )
            .help( UTF8STDSTR( _( "Comma separated list of exact net names to include "
                                  "(default: all nets)" ) ) )
            .metavar( "NET_LIST" );

    m_argParser.add_argument( ARG_NO_MERGE )
            .help( UTF8STDSTR( _( "Do not boolean-merge overlapping copper shapes or subtract "
                                  "drill holes per layer/net" ) ) )
            .flag();

    m_argParser.add_argument( ARG_CHECK_ZONES )
            .help( UTF8STDSTR( _( ARG_CHECK_ZONES_DESC ) ) )
            .flag();

    m_argParser.add_argument( ARG_MAX_ERROR_MM )
            .default_value( 0.01 )
            .scan<'g', double>()
            .help( UTF8STDSTR( _( "Maximum arc/circle linearization error in mm (default: 0.01)" ) ) )
            .metavar( "MM" );
}


int CLI::PCB_EXPORT_COPPER_JSON_COMMAND::doPerform( KIWAY& aKiway )
{
    std::unique_ptr<JOB_EXPORT_PCB_COPPER_JSON> job( new JOB_EXPORT_PCB_COPPER_JSON() );

    job->m_filename = m_argInput;

    if( !wxFile::Exists( job->m_filename ) )
    {
        wxFprintf( stderr, _( "Board file does not exist or is not accessible\n" ) );
        return CLI::EXIT_CODES::ERR_INVALID_INPUT_FILE;
    }

    wxString layers = From_UTF8( m_argParser.get<std::string>( ARG_LAYERS ).c_str() );

    if( !layers.IsEmpty() )
        job->m_argLayers = layers;

    wxString nets = From_UTF8( m_argParser.get<std::string>( ARG_NETS ).c_str() );

    if( !nets.IsEmpty() )
        job->m_argNets = nets;

    job->m_mergePolygons = !m_argParser.get<bool>( ARG_NO_MERGE );
    job->m_checkZonesBeforeExport = m_argParser.get<bool>( ARG_CHECK_ZONES );
    job->m_maxErrorMm = m_argParser.get<double>( ARG_MAX_ERROR_MM );

    if( job->m_maxErrorMm <= 0.0 )
    {
        wxFprintf( stderr, _( "--max-error-mm must be greater than 0\n" ) );
        return CLI::EXIT_CODES::ERR_ARGS;
    }

    job->SetConfiguredOutputPath( m_argOutput );

    return aKiway.ProcessJob( KIWAY::FACE_PCB, job.get() );
}
