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


#pragma once

#include <kiway_player.h>
#include <multiboard/mb_editor.h>
#include <filesystem>

class KICAD_MANAGER_FRAME;
class TOOL_ACTION;

namespace MULTIBOARD
{
class MB_CONTROL;

class MB_FRAME : public KIWAY_PLAYER, public MB_EDITOR
{
public:
    MB_FRAME( KICAD_MANAGER_FRAME* aParent, FRAME_T aType, const wxString& aTitle );
    ~MB_FRAME() override;

    bool OpenProjectFiles( const std::vector<wxString>& aFiles, int aCtl = 0 ) override;
    wxString GetCurrentFileName() const override;
    wxWindow* GetToolCanvas() const override { return m_canvasWindow; }
    void SetModified( bool aModified = true );
    bool IsModified() const { return m_modified; }
    bool HasUnsavedChanges() const override { return IsModified(); }
    bool ReloadSavedSource() override { return !IsModified() && LoadFile( m_filePath ); }

protected:
    virtual bool LoadFile( const std::filesystem::path& aPath ) = 0;
    virtual bool SaveFile( const std::filesystem::path& aPath ) = 0;
    virtual void RunCommand( const TOOL_EVENT& aEvent ) = 0;

    void FinishLayout( wxWindow* aCanvas, wxWindow* aInspector, wxWindow* aResults );
    void RecreateToolbars() override;
    void doReCreateMenuBar() override;
    bool canCloseWindow( wxCloseEvent& aEvent ) override;
    APP_SETTINGS_BASE* config() const override;
    WINDOW_SETTINGS* GetWindowSettings( APP_SETTINGS_BASE* aCfg ) override;
    void SaveSettings( APP_SETTINGS_BASE* aCfg ) override;

    KICAD_MANAGER_FRAME*  m_manager;
    std::filesystem::path m_filePath;

private:
    friend class MB_CONTROL;

    bool IsSchematic() const { return IsType( FRAME_MULTIBOARD_SCH ); }
    bool ConfirmSave();
    bool Save();
    void Open();
    void Dispatch( const TOOL_EVENT& aEvent );

    wxWindow* m_canvasWindow = nullptr;
    wxString  m_editorTitle;
    bool      m_modified = false;
};

namespace MB_ACTIONS
{
extern TOOL_ACTION addBoard;
extern TOOL_ACTION addConnection;
extern TOOL_ACTION connections;
extern TOOL_ACTION importChanges;
extern TOOL_ACTION updateBoards;
extern TOOL_ACTION runErc;
extern TOOL_ACTION assembly;
extern TOOL_ACTION collisions;
extern TOOL_ACTION exportStep;
extern TOOL_ACTION iso;
extern TOOL_ACTION front;
extern TOOL_ACTION side;
extern TOOL_ACTION top;
}
} // namespace MULTIBOARD
