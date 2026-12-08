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

#ifndef KICAD_MULTIBOARD_MB_SCH_FRAME_H
#define KICAD_MULTIBOARD_MB_SCH_FRAME_H

#include <multiboard/mb_erc.h>
#include <multiboard/mb_types.h>

#include <wx/frame.h>
#include <wx/panel.h>

#include <filesystem>
#include <string>
#include <vector>

class wxListCtrl;
class wxStaticText;
class wxTextCtrl;

namespace MULTIBOARD
{

class MB_SCH_CANVAS;

class MB_SCH_FRAME : public wxFrame
{
public:
    MB_SCH_FRAME( wxWindow* aParent, const std::filesystem::path& aFilePath = {} );

    bool LoadFile( const std::filesystem::path& aPath );
    bool SaveFile( const std::filesystem::path& aPath );

    MB_SCHEMATIC&                        Schematic() { return m_schematic; }
    const MB_SCHEMATIC&                  Schematic() const { return m_schematic; }
    const std::vector<MB_ERC_VIOLATION>& Violations() const { return m_violations; }

    void OpenConnectionManager();
    void OpenEcoPreview( ECO_DIRECTION aDirection );
    void ApplyImportEcoAndShowManager();
    void OpenAssembly3D();
    void RefreshAll();

private:
    void OnOpen( wxCommandEvent& aEvent );
    void OnSave( wxCommandEvent& aEvent );
    void OnAddModule( wxCommandEvent& aEvent );
    void OnAddConnection( wxCommandEvent& aEvent );
    void OnConnectionManager( wxCommandEvent& aEvent );
    void OnImportEco( wxCommandEvent& aEvent );
    void OnPushEco( wxCommandEvent& aEvent );
    void OnRunErc( wxCommandEvent& aEvent );
    void OnOpenAssembly3D( wxCommandEvent& aEvent );
    void OnFitView( wxCommandEvent& aEvent );
    void UpdateInspector();

    friend class MB_SCH_CANVAS;

    std::filesystem::path         m_filePath;
    MB_SCHEMATIC                  m_schematic;
    std::vector<MB_ERC_VIOLATION> m_violations;
    std::string                   m_selectedModuleId;
    std::string                   m_selectedConnId;

    MB_SCH_CANVAS* m_canvas = nullptr;
    wxStaticText*  m_inspectorTitle = nullptr;
    wxTextCtrl*    m_inspectorDetails = nullptr;
    wxListCtrl*    m_ercSummary = nullptr;
};

} // namespace MULTIBOARD

#endif // KICAD_MULTIBOARD_MB_SCH_FRAME_H
