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

#ifndef MULTIBOARD_DIALOGS_H
#define MULTIBOARD_DIALOGS_H

#include "multiboard_erc.h"

#include <dialog_shim.h>

#include <functional>

class wxButton;
class wxChoice;
class wxDataViewListCtrl;
class wxGrid;
class wxGridEvent;
class wxListCtrl;
class wxStaticText;
class wxTextCtrl;


/**
 * Altium-style Connection Manager: every pin of every inter-board connection with the board,
 * connector, pin and child net on both sides, the propagated system net, the connection type and
 * its status.  The "To Pin" column edits the pin map (pin swap); the lower list shows the ERC
 * findings for the selected connection.
 */
class DIALOG_MB_CONNECTION_MANAGER : public DIALOG_SHIM
{
public:
    DIALOG_MB_CONNECTION_MANAGER( wxWindow* aParent, MB_SYSTEM& aSystem, const MB_LIVE* aLive,
                                  const std::string& aFocusConnection = {} );

    bool Modified() const { return m_modified; }

    std::function<void()> OnImportChanges;
    std::function<void()> OnUpdateChildren;

private:
    void rebuild();
    void fillRows();
    void fillErc();
    void onCellChanged( wxGridEvent& aEvent );
    void onSelectCell( wxGridEvent& aEvent );
    void onFilter( wxCommandEvent& aEvent );
    void onSwap( wxCommandEvent& aEvent );
    void onReset( wxCommandEvent& aEvent );
    void onExport( wxCommandEvent& aEvent );

    int  selectedConnection() const;

    MB_SYSTEM&                 m_system;
    const MB_LIVE*             m_live;
    std::vector<MB_LINK_ROW>   m_rows;
    std::vector<MB_ERC_ITEM>   m_erc;
    std::vector<size_t>        m_visibleRows;   ///< indices into m_rows shown in the grid
    wxChoice*                  m_filter = nullptr;
    wxGrid*                    m_grid = nullptr;
    wxListCtrl*                m_ercList = nullptr;
    wxStaticText*              m_summary = nullptr;
    bool                       m_modified = false;
};


/**
 * ECO preview: the planned actions as a checklist with before/after values.  Execute applies
 * the checked actions through the given callback and shows its report.
 */
class DIALOG_MB_ECO : public DIALOG_SHIM
{
public:
    DIALOG_MB_ECO( wxWindow* aParent, const wxString& aTitle, const wxString& aHeading,
                   std::vector<MB_ECO_ACTION> aActions,
                   std::function<wxString( const std::vector<MB_ECO_ACTION>& )> aExecute );

    bool Executed() const { return m_executed; }

private:
    void onExecute( wxCommandEvent& aEvent );
    void onSelectAll( bool aState );

    std::vector<MB_ECO_ACTION>                                    m_actions;
    std::function<wxString( const std::vector<MB_ECO_ACTION>& )> m_execute;
    wxDataViewListCtrl*                                           m_list = nullptr;
    wxTextCtrl*                                                   m_report = nullptr;
    wxButton*                                                     m_executeButton = nullptr;
    bool                                                          m_executed = false;
};


/// Add a connection: choose type, the two board entries and an optional harness name.
class DIALOG_MB_ADD_CONNECTION : public DIALOG_SHIM
{
public:
    DIALOG_MB_ADD_CONNECTION( wxWindow* aParent, const MB_SYSTEM& aSystem );

    MB_CONNECTION Connection() const;

private:
    const MB_SYSTEM&         m_system;
    std::vector<std::pair<std::string, std::string>> m_entries;
    wxChoice*                m_type = nullptr;
    wxChoice*                m_from = nullptr;
    wxChoice*                m_to = nullptr;
    wxTextCtrl*              m_harness = nullptr;
    wxTextCtrl*              m_length = nullptr;
};

#endif // MULTIBOARD_DIALOGS_H
