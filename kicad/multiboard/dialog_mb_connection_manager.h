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

#ifndef KICAD_MULTIBOARD_DIALOG_CONNECTION_MANAGER_H
#define KICAD_MULTIBOARD_DIALOG_CONNECTION_MANAGER_H

#include <multiboard/mb_eco.h>
#include <multiboard/mb_erc.h>
#include <multiboard/mb_types.h>

#include <dialog_shim.h>

#include <vector>

class wxChoice;
class WX_GRID;
class wxGridEvent;
class wxListCtrl;
class wxListEvent;
class wxStaticText;

namespace MULTIBOARD
{

class DIALOG_MB_ECO_PREVIEW : public DIALOG_SHIM
{
public:
    DIALOG_MB_ECO_PREVIEW( wxWindow* aParent, ECO_DIRECTION aDirection,
                           std::vector<MB_ECO_ACTION> aActions );

    const std::vector<MB_ECO_ACTION>& GetActions() const { return m_actions; }

private:
    void PopulateGrid();
    void SyncCheckboxesFromGrid();
    void OnSelectAll( wxCommandEvent& aEvent );
    void OnSelectNone( wxCommandEvent& aEvent );
    bool TransferDataFromWindow() override;

    ECO_DIRECTION              m_direction;
    std::vector<MB_ECO_ACTION> m_actions;
    WX_GRID*                    m_grid = nullptr;
    wxStaticText*              m_summary = nullptr;
};

class MB_SCH_FRAME;

class DIALOG_MB_CONNECTION_MANAGER : public DIALOG_SHIM
{
public:
    explicit DIALOG_MB_CONNECTION_MANAGER( MB_SCH_FRAME* aParent );

    bool WasModified() const { return m_modified; }

    /// Programmatically open the ECO preview dialog (used by UI actions and capture tests).
    void ShowEcoPreview( ECO_DIRECTION aDirection );

private:
    struct ROW_REF
    {
        size_t conn_idx;
        size_t map_idx;
    };

    void RebuildTable();
    void RefreshErc();
    void OnFilterChanged( wxCommandEvent& aEvent );
    bool TransferDataFromWindow() override;
    void OnCellChanging( wxGridEvent& aEvent );
    void OnCellChanged( wxGridEvent& aEvent );
    void OnSwapPins( wxCommandEvent& aEvent );
    void OnReversePinout( wxCommandEvent& aEvent );
    void OnRunErc( wxCommandEvent& aEvent );
    void OnImportEco( wxCommandEvent& aEvent );
    void OnPushEco( wxCommandEvent& aEvent );
    void OnViolationSelected( wxListEvent& aEvent );

    MB_SCH_FRAME*        m_frame;
    MB_SCHEMATIC&        m_schematic;
    std::vector<ROW_REF> m_visibleRows;
    bool                 m_modified = false;

    wxStaticText* m_statsLabel = nullptr;
    wxStaticText* m_ercBadge = nullptr;
    wxChoice*     m_filterChoice = nullptr;
    WX_GRID*       m_grid = nullptr;
    wxListCtrl*   m_ercList = nullptr;
};

} // namespace MULTIBOARD

#endif // KICAD_MULTIBOARD_DIALOG_CONNECTION_MANAGER_H
