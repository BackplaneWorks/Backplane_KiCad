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

#ifndef KICAD_MULTIBOARD_MB_ASM_FRAME_H
#define KICAD_MULTIBOARD_MB_ASM_FRAME_H

#include <multiboard/mb_assembly_solver.h>
#include <multiboard/mb_discovery.h>
#include <multiboard/mb_types.h>

#include <wx/frame.h>

#include <filesystem>
#include <map>
#include <string>
#include <vector>

class wxCheckBox;
class wxListCtrl;
class wxListEvent;
class wxSpinCtrlDouble;
class wxStaticText;

namespace MULTIBOARD
{

class MB_ASM_VIEWPORT;

class MB_ASM_FRAME : public wxFrame
{
public:
    MB_ASM_FRAME( wxWindow* aParent, const std::filesystem::path& aFilePath = {} );

    bool LoadFile( const std::filesystem::path& aPath );
    bool SaveFile( const std::filesystem::path& aPath );

    MB_ASSEMBLY&                                  Assembly() { return m_assembly; }
    const MB_ASSEMBLY&                            Assembly() const { return m_assembly; }
    const std::map<std::string, MB_PCB_GEOMETRY>& Geometries() const { return m_geometries; }
    const std::vector<MB_COLLISION_INFO>&         Collisions() const { return m_collisions; }

    void ResolveAndRefresh();
    void SetStandoffForTest( double aStandoffMm );

private:
    void ReloadGeometries();
    void PopulateLists();
    void LoadSelectedInstanceControls();
    void LoadSelectedMateControls();

    void OnOpen( wxCommandEvent& aEvent );
    void OnSave( wxCommandEvent& aEvent );
    void OnApplyTransform( wxCommandEvent& aEvent );
    void OnApplyMate( wxCommandEvent& aEvent );
    void OnCheckCollisions( wxCommandEvent& aEvent );
    void OnExportStep( wxCommandEvent& aEvent );
    void OnCameraPreset( double aYawDeg, double aPitchDeg );
    void OnInstanceSelected( wxListEvent& aEvent );
    void OnMateSelected( wxListEvent& aEvent );

    friend class MB_ASM_VIEWPORT;

    std::filesystem::path                  m_filePath;
    MB_ASSEMBLY                            m_assembly;
    std::map<std::string, MB_PCB_GEOMETRY> m_geometries;
    std::vector<MB_COLLISION_INFO>         m_collisions;
    int                                    m_selectedInst = 0;
    int                                    m_selectedMate = 0;

    MB_ASM_VIEWPORT*  m_viewport = nullptr;
    wxListCtrl*       m_instList = nullptr;
    wxSpinCtrlDouble* m_tx = nullptr;
    wxSpinCtrlDouble* m_ty = nullptr;
    wxSpinCtrlDouble* m_tz = nullptr;
    wxSpinCtrlDouble* m_rx = nullptr;
    wxSpinCtrlDouble* m_ry = nullptr;
    wxSpinCtrlDouble* m_rz = nullptr;

    wxListCtrl*       m_mateList = nullptr;
    wxSpinCtrlDouble* m_standoff = nullptr;
    wxSpinCtrlDouble* m_offX = nullptr;
    wxSpinCtrlDouble* m_offY = nullptr;
    wxCheckBox*       m_flip = nullptr;
    wxSpinCtrlDouble* m_rotDeg = nullptr;

    wxStaticText*     m_collisionBanner = nullptr;
    wxListCtrl*       m_collisionList = nullptr;
};

} // namespace MULTIBOARD

#endif // KICAD_MULTIBOARD_MB_ASM_FRAME_H
