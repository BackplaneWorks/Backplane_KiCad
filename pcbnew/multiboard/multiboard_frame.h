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

#ifndef MULTIBOARD_FRAME_H
#define MULTIBOARD_FRAME_H

// No OpenCASCADE headers here: this is included by pcbnew.cpp, where OCCT's Handle() macro
// would clash with the API handler declarations.
#include "multiboard_erc.h"

#include <wx/frame.h>

#include <memory>
#include <optional>

class KIWAY;
class MB_GEOMETRY_CACHE;
class MB_ASSEMBLY_PANEL;
class MB_SCHEMATIC_CANVAS;
class wxListCtrl;
class wxListEvent;
class wxNotebook;


/**
 * The Multi-Board Design window, created by the PCB kiface (KIFACE_MULTIBOARD_FRAME): the system
 * schematic sheet and the 3D assembly workspace in tabs, a cross-board ERC message list, and the
 * Connection Manager / Import Changes / Update Child Boards commands.
 */
class MULTIBOARD_FRAME : public wxFrame
{
public:
    MULTIBOARD_FRAME( wxWindow* aParent, KIWAY* aKiway );
    ~MULTIBOARD_FRAME() override;

    /// Open a .kicad_mbsch (its .kicad_mbasm beside it is opened too) or a .kicad_mbasm.
    bool OpenFile( const wxString& aPath );

    /// Create a new, empty system schematic at aPath and open it.
    bool NewFile( const wxString& aPath );

    void ShowAssemblyTab();
    void ShowSchematicTab();
    void ShowConnectionManager( const std::string& aFocus = {} );
    void RunErc();
    void ImportChanges();
    void UpdateChildBoards();

    static MULTIBOARD_FRAME* Find();

private:
    void buildMenus();
    void buildToolbar();
    void refreshAll();
    void setModified();
    void updateTitle();
    bool save();
    void reloadLive();
    void fillMessages();

    void onClose( wxCloseEvent& aEvent );
    void onMessageActivated( wxListEvent& aEvent );
    void onAddModule();
    void onAddConnection();
    void onDeleteSelection();

    KIWAY*                             m_kiway;
    wxString                           m_systemPath;
    wxString                           m_assemblyPath;
    MB_SYSTEM                          m_system;
    MB_ASSEMBLY                        m_assembly;
    MB_LIVE                            m_live;
    std::vector<MB_ERC_ITEM>           m_erc;
    std::unique_ptr<MB_GEOMETRY_CACHE> m_cache;
    bool                               m_modified = false;
    bool                               m_assemblyLoaded = false;

    wxNotebook*          m_book = nullptr;
    MB_SCHEMATIC_CANVAS* m_canvas = nullptr;
    MB_ASSEMBLY_PANEL*   m_assemblyPanel = nullptr;
    wxListCtrl*          m_messages = nullptr;
};

#endif // MULTIBOARD_FRAME_H
