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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef COMMAND_PALETTE_H
#define COMMAND_PALETTE_H

#include <functional>
#include <map>
#include <string>
#include <vector>

#include <wx/dialog.h>

#include <frame_type.h>
#include <tool/command_palette_model.h>

class COMMAND_PALETTE_LIST;
class EDA_BASE_FRAME;
class TOOL_MANAGER;
class wxStaticText;
class wxTextCtrl;

/**
 * Something a palette row does that is not a TOOL_ACTION: a place to go to, supplied by an
 * editor (a footprint to zoom to, a net to highlight, a layer to make active).
 */
struct COMMAND_PALETTE_ITEM
{
    COMMAND_PALETTE_ENTRY entry;   ///< Its @c scope says what the person types to list it
    std::function<void()> run;
};

/// Fills in the items an editor frame offers at the moment the palette opens.
using COMMAND_PALETTE_PROVIDER =
        std::function<void( EDA_BASE_FRAME* aFrame, std::vector<COMMAND_PALETTE_ITEM>& aItems )>;


/**
 * The command palette: a small box over the editor where every command of the frame is found
 * by typing a few letters of its name and run with Enter.  Each row shows the command's icon,
 * name, the tool it belongs to and its hotkey; commands that cannot run now are greyed, and
 * the ones run recently come first.
 */
class COMMAND_PALETTE : public wxDialog
{
public:
    COMMAND_PALETTE( EDA_BASE_FRAME* aParent );

    /**
     * Show the palette over a frame, and run what the person picks.
     *
     * @return true when a command was run.
     */
    static bool Run( EDA_BASE_FRAME* aFrame );

    /**
     * List the commands a tool manager can run now: every action with a name whose tool is
     * registered there, with its hotkey and its enabled and checked state.
     */
    static std::vector<COMMAND_PALETTE_ENTRY> CollectCommands( TOOL_MANAGER* aToolManager );

    /**
     * Have the palette of one kind of frame also list what a provider supplies.  Registering
     * again for the same frame type replaces the provider.
     */
    static void RegisterProvider( FRAME_T aFrameType, COMMAND_PALETTE_PROVIDER aProvider );

    /**
     * Make a readable category from an action's name
     * ("pcbnew.InteractiveRouter.SingleTrack" gives "Interactive Router").
     */
    static wxString CategoryFromActionName( const std::string& aActionName );

    /// The entry picked (an action's name or a provider item's id), or empty when dismissed.
    const std::string& Chosen() const { return m_chosen; }

    /// What a provider's item does, by its id; empty for an action.
    std::function<void()> ChosenRun() const;

private:
    void onText( wxCommandEvent& aEvent );
    void onCharHook( wxKeyEvent& aEvent );
    void onActivate( wxActivateEvent& aEvent );
    void onListClick( wxMouseEvent& aEvent );
    void onListMotion( wxMouseEvent& aEvent );

    void refilter();
    void moveSelection( int aDelta );
    void accept();
    void dismiss();

    wxString scopeHint() const;

    COMMAND_PALETTE_MODEL              m_model;
    std::map<std::string, std::function<void()>> m_itemRuns;
    std::vector<COMMAND_PALETTE_MATCH> m_matches;

    wxTextCtrl*           m_search;
    COMMAND_PALETTE_LIST* m_list;
    wxStaticText*         m_status;

    std::string m_chosen;
    bool        m_closing;
    bool        m_wasActive;   ///< Activated at least once, so a deactivation is a real one
};

#endif // COMMAND_PALETTE_H
