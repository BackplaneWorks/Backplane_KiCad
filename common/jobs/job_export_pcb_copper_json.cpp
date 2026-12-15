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

#include "job_export_pcb_copper_json.h"

#include <i18n_utility.h>
#include <jobs/job_registry.h>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>

JOB_EXPORT_PCB_COPPER_JSON::JOB_EXPORT_PCB_COPPER_JSON() :
        JOB( "copper_json", false ),
        m_filename(),
        m_mergePolygons( true ),
        m_checkZonesBeforeExport( false ),
        m_maxErrorMm( 0.01 )
{
    m_params.emplace_back( new JOB_PARAM<bool>( "merge_polygons", &m_mergePolygons, m_mergePolygons ) );
    m_params.emplace_back(
            new JOB_PARAM<bool>( "check_zones", &m_checkZonesBeforeExport, m_checkZonesBeforeExport ) );
    m_params.emplace_back( new JOB_PARAM<double>( "max_error_mm", &m_maxErrorMm, m_maxErrorMm ) );
}


wxString JOB_EXPORT_PCB_COPPER_JSON::GetDefaultDescription() const
{
    return _( "Export merged copper polygons and stackup Z-heights as JSON" );
}


wxString JOB_EXPORT_PCB_COPPER_JSON::GetSettingsDialogTitle() const
{
    return _( "Export Copper JSON Job Settings" );
}


void JOB_EXPORT_PCB_COPPER_JSON::SetDefaultOutputPath( const wxString& aReferenceName )
{
    wxFileName fn( aReferenceName );

    fn.SetName( fn.GetName() + wxS( "_copper" ) );
    fn.SetExt( FILEEXT::JsonFileExtension );

    SetWorkingOutputPath( fn.GetFullName() );
}


REGISTER_JOB( pcb_export_copper_json, _HKI( "PCB: Export Copper Polygons (JSON)" ), KIWAY::FACE_PCB,
              JOB_EXPORT_PCB_COPPER_JSON );
