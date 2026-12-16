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


#include "mb_frame.h"
#include "../kicad_manager_frame.h"
#include "../pgm_kicad.h"

#include <base_units.h>
#include <bitmaps.h>
#include <confirm.h>
#include <kiway.h>
#include <settings/kicad_settings.h>
#include <tool/action_menu.h>
#include <tool/action_manager.h>
#include <tool/action_toolbar.h>
#include <tool/actions.h>
#include <tool/tool_dispatcher.h>
#include <tool/tool_interactive.h>
#include <tool/tool_manager.h>
#include <widgets/wx_menubar.h>
#include <wx/filedlg.h>

namespace MULTIBOARD
{
namespace MB_ACTIONS
{
TOOL_ACTION addBoard( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.addBoard" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Add Child Board..." ) )
        .Icon( BITMAPS::add_board ) );

TOOL_ACTION addConnection( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.addConnection" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Add Connection..." ) )
        .Icon( BITMAPS::link ) );

TOOL_ACTION connections( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.connections" )
        .Scope( AS_GLOBAL )
        .DefaultHotkey( MD_CTRL + 'M' )
        .FriendlyName( wxTRANSLATE( "Connection Manager..." ) )
        .Icon( BITMAPS::list_nets ) );

TOOL_ACTION importChanges( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.importChanges" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Import Changes from Child Boards..." ) )
        .Icon( BITMAPS::update_sch_from_pcb ) );

TOOL_ACTION updateBoards( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.updateBoards" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Update Child Boards..." ) )
        .Icon( BITMAPS::update_pcb_from_sch ) );

TOOL_ACTION runErc( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.runErc" )
        .Scope( AS_GLOBAL )
        .DefaultHotkey( MD_CTRL + MD_SHIFT + 'E' )
        .FriendlyName( wxTRANSLATE( "Run Cross-Board ERC" ) )
        .Icon( BITMAPS::erc ) );

TOOL_ACTION assembly( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.assembly" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Open 3D Assembly" ) )
        .Icon( BITMAPS::axis3d ) );

TOOL_ACTION collisions( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.collisions" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Check Collisions" ) )
        .Icon( BITMAPS::drc ) );

TOOL_ACTION exportStep( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.exportStep" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Export STEP..." ) )
        .Icon( BITMAPS::export_step ) );

TOOL_ACTION iso( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.iso" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Isometric View" ) )
        .Icon( BITMAPS::axis3d ) );

TOOL_ACTION front( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.front" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Front View" ) )
        .Icon( BITMAPS::axis3d_front ) );

TOOL_ACTION side( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.side" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Right View" ) )
        .Icon( BITMAPS::axis3d_right ) );

TOOL_ACTION top( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.top" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Top View" ) )
        .Icon( BITMAPS::axis3d_top ) );

TOOL_ACTION properties( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.properties" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Properties" ) ) );

TOOL_ACTION results( TOOL_ACTION_ARGS()
        .Name( "multiboard.Control.results" )
        .Scope( AS_GLOBAL )
        .FriendlyName( wxTRANSLATE( "Results" ) ) );
} // namespace MB_ACTIONS

using namespace MB_ACTIONS;

class MB_CONTROL : public TOOL_INTERACTIVE
{
public:
    explicit MB_CONTROL( MB_FRAME* aFrame ) :
            TOOL_INTERACTIVE( "multiboard.Control" ), m_frame( aFrame )
    {
    }

    void Reset( RESET_REASON ) override {}

    void setTransitions() override
    {
        Go( &MB_CONTROL::Run, ACTIONS::updateMenu.MakeEvent() );
        Go( &MB_CONTROL::Run, ACTIONS::open.MakeEvent() );
        Go( &MB_CONTROL::Run, ACTIONS::save.MakeEvent() );
        Go( &MB_CONTROL::Run, properties.MakeEvent() );
        Go( &MB_CONTROL::Run, results.MakeEvent() );

        if( m_frame->IsSchematic() )
        {
            Go( &MB_CONTROL::Run, ACTIONS::zoomFitScreen.MakeEvent() );

            for( auto* action : { &addBoard, &addConnection, &connections, &importChanges,
                                  &updateBoards, &runErc, &assembly } )
                Go( &MB_CONTROL::Run, action->MakeEvent() );
        }
        else
        {
            for( auto* action : { &collisions, &exportStep, &iso, &front, &side, &top } )
                Go( &MB_CONTROL::Run, action->MakeEvent() );
        }
    }

private:
    int Run( const TOOL_EVENT& aEvent )
    {
        if( aEvent.IsAction( &ACTIONS::updateMenu ) )
            aEvent.Parameter<ACTION_MENU*>()->UpdateAll();
        else
            m_frame->Dispatch( aEvent );

        return 0;
    }

    MB_FRAME* m_frame;
};


MB_FRAME::MB_FRAME( KICAD_MANAGER_FRAME* aParent, FRAME_T aType, const wxString& aTitle ) :
        KIWAY_PLAYER( &aParent->Kiway(), aParent, aType, aTitle, wxDefaultPosition,
                      wxDefaultSize, KICAD_DEFAULT_DRAWFRAME_STYLE,
                      aType == FRAME_MULTIBOARD_SCH ? "MultiBoardSch" : "MultiBoardAsm",
                      unityScale ),
        m_manager( aParent ),
        m_editorTitle( aTitle )
{
    LoadWindowSettings( GetWindowSettings( config() ) );
    m_toolManager = new TOOL_MANAGER;
    m_toolManager->SetEnvironment( nullptr, nullptr, nullptr, config(), this );
    m_toolDispatcher = new TOOL_DISPATCHER( m_toolManager );
    m_toolManager->RegisterTool( new MB_CONTROL( this ) );
    m_toolManager->InitTools();

    Bind( wxEVT_CHAR, &TOOL_DISPATCHER::DispatchWxEvent, m_toolDispatcher );
    Bind( wxEVT_CHAR_HOOK, &TOOL_DISPATCHER::DispatchWxEvent, m_toolDispatcher );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { Close(); }, wxID_CLOSE );

    m_auimgr.SetManagedWindow( this );
    m_auimgr.SetFlags( wxAUI_MGR_LIVE_RESIZE );
    m_auimgr.SetDockSizeConstraint( 0.60, 0.45 );
    CreateStatusBar( 2 );
}


MB_FRAME::~MB_FRAME()
{
    Unbind( wxEVT_CHAR, &TOOL_DISPATCHER::DispatchWxEvent, m_toolDispatcher );
    Unbind( wxEVT_CHAR_HOOK, &TOOL_DISPATCHER::DispatchWxEvent, m_toolDispatcher );
    m_toolManager->ShutdownAllTools();
    if( m_tbTopMain )
        m_tbTopMain->SetToolManager( nullptr );
    m_auimgr.UnInit();
    delete m_toolDispatcher;
    delete m_toolManager;
}


APP_SETTINGS_BASE* MB_FRAME::config() const
{
    return PgmTop().PgmSettings();
}


WINDOW_SETTINGS* MB_FRAME::GetWindowSettings( APP_SETTINGS_BASE* aCfg )
{
    auto* settings = static_cast<KICAD_SETTINGS*>( aCfg );
    return IsSchematic() ? &settings->m_MultiBoardSch : &settings->m_MultiBoardAsm;
}


void MB_FRAME::SaveSettings( APP_SETTINGS_BASE* aCfg )
{
    // The manager owns recent projects. Only save this editor's window and docks.
    SaveWindowSettings( GetWindowSettings( aCfg ) );
}


void MB_FRAME::FinishLayout( wxWindow* aCanvas, wxWindow* aInspector, wxWindow* aResults )
{
    m_canvasWindow = aCanvas;
    m_auimgr.AddPane( aCanvas, EDA_PANE().Canvas().Center().Name( "DrawFrame" ) );
    m_auimgr.AddPane( aInspector, EDA_PANE().Palette().Right().Name( "Inspector" )
            .Caption( IsSchematic() ? _( "Properties" ) : _( "Boards and Mates" ) )
            .CloseButton().Layer( 1 ).BestSize( FromDIP( IsSchematic() ? 340 : 580 ), -1 )
            .MinSize( FromDIP( IsSchematic() ? 180 : 320 ), FromDIP( 150 ) ) );
    m_auimgr.AddPane( aResults, EDA_PANE().Palette().Bottom().Name( "Results" )
            .Caption( IsSchematic() ? _( "Cross-Board ERC" ) : _( "Collisions" ) )
            .CloseButton().BestSize( -1, FromDIP( IsSchematic() ? 170 : 150 ) ).MinSize( -1, FromDIP( 70 ) ) );

    ACTION_MANAGER* manager = m_toolManager->GetActionManager();
    manager->SetConditions( properties, ACTION_CONDITIONS().Check(
            [this]( const SELECTION& ) { return m_auimgr.GetPane( "Inspector" ).IsShown(); } ) );
    manager->SetConditions( results, ACTION_CONDITIONS().Check(
            [this]( const SELECTION& ) { return m_auimgr.GetPane( "Results" ).IsShown(); } ) );

    RecreateToolbars();
    doReCreateMenuBar();
    RestoreAuiLayout();
    FinishAUIInitialization();
}


void MB_FRAME::RecreateToolbars()
{
    if( !m_tbTopMain )
    {
        m_tbTopMain = new ACTION_TOOLBAR( this );
        m_tbTopMain->SetAuiManager( &m_auimgr );
    }
    else
    {
        m_tbTopMain->ClearToolbar();
    }

    m_tbTopMain->Add( ACTIONS::open );
    m_tbTopMain->Add( ACTIONS::save );
    m_tbTopMain->AddSeparator();

    if( IsSchematic() )
    {
        m_tbTopMain->Add( ACTIONS::zoomFitScreen );
        m_tbTopMain->AddSeparator();
        m_tbTopMain->Add( addBoard );
        m_tbTopMain->Add( addConnection );
        m_tbTopMain->Add( connections );
        m_tbTopMain->AddSeparator();
        m_tbTopMain->Add( runErc );
        m_tbTopMain->Add( importChanges );
        m_tbTopMain->Add( updateBoards );
        m_tbTopMain->AddSeparator();
        m_tbTopMain->Add( assembly );
    }
    else
    {
        m_tbTopMain->Add( exportStep );
        m_tbTopMain->AddSeparator();
        m_tbTopMain->Add( iso );
        m_tbTopMain->Add( front );
        m_tbTopMain->Add( side );
        m_tbTopMain->Add( top );
        m_tbTopMain->AddSeparator();
        m_tbTopMain->Add( collisions );
    }

    m_tbTopMain->Realize();

    if( !m_auimgr.GetPane( m_tbTopMain ).IsOk() )
        m_auimgr.AddPane( m_tbTopMain, EDA_PANE().HToolbar().Name( "TopMainToolbar" ).Top().Layer( 2 ) );

    m_auimgr.Update();
}


void MB_FRAME::doReCreateMenuBar()
{
    auto* control = m_toolManager->GetTool<MB_CONTROL>();
    auto* old = GetMenuBar();
    auto* bar = new WX_MENUBAR();
    auto* file = new ACTION_MENU( false, control );
    auto* view = new ACTION_MENU( false, control );
    auto* inspect = new ACTION_MENU( false, control );

    file->Add( ACTIONS::open );
    file->Add( ACTIONS::save );

    if( !IsSchematic() )
    {
        file->AppendSeparator();
        file->Add( exportStep );
    }

    file->AppendSeparator();
    file->AddClose( m_editorTitle );
    bar->Append( file, _( "&File" ) );

    if( IsSchematic() )
        view->Add( ACTIONS::zoomFitScreen );
    else
    {
        view->Add( iso );
        view->Add( front );
        view->Add( side );
        view->Add( top );
    }

    view->AppendSeparator();

    view->Add( properties, true, m_auimgr.GetPane( "Inspector" ).caption );
    view->Add( results, true, m_auimgr.GetPane( "Results" ).caption );
    bar->Append( view, _( "&View" ) );

    if( IsSchematic() )
    {
        auto* place = new ACTION_MENU( false, control );
        place->Add( addBoard );
        place->Add( addConnection );
        bar->Append( place, _( "&Place" ) );
        inspect->Add( connections );
        inspect->Add( runErc );
    }
    else
    {
        inspect->Add( collisions );
    }

    bar->Append( inspect, _( "&Inspect" ) );

    if( IsSchematic() )
    {
        auto* tools = new ACTION_MENU( false, control );
        tools->Add( importChanges );
        tools->Add( updateBoards );
        tools->AppendSeparator();
        tools->Add( assembly );
        bar->Append( tools, _( "&Tools" ) );
    }

    SetMenuBar( bar );
    delete old;
}


void MB_FRAME::Dispatch( const TOOL_EVENT& aEvent )
{
    if( aEvent.IsAction( &ACTIONS::open ) )
        Open();
    else if( aEvent.IsAction( &ACTIONS::save ) )
        Save();
    else if( aEvent.IsAction( &properties ) || aEvent.IsAction( &results ) )
    {
        auto& pane = m_auimgr.GetPane( aEvent.IsAction( &properties ) ? "Inspector" : "Results" );
        pane.Show( !pane.IsShown() );
        m_auimgr.Update();
    }
    else
        RunCommand( aEvent );
}


wxString MB_FRAME::GetCurrentFileName() const
{
    return wxString::FromUTF8( m_filePath.string() );
}


void MB_FRAME::SetModified( bool aModified )
{
    m_modified = aModified;
    wxString name = m_filePath.empty() ? _( "Untitled" )
                                       : wxString::FromUTF8( m_filePath.filename().string() );
    SetTitle( ( m_modified ? "*" : "" ) + name + " — " + m_editorTitle );
}


bool MB_FRAME::ConfirmSave()
{
    return !m_modified || HandleUnsavedChanges( this, _( "Save changes before closing?" ),
                                                 [this]() { return Save(); } );
}


bool MB_FRAME::canCloseWindow( wxCloseEvent& aEvent )
{
    return !aEvent.CanVeto() || ConfirmSave();
}


bool MB_FRAME::OpenProjectFiles( const std::vector<wxString>& aFiles, int )
{
    if( aFiles.size() != 1 )
        return false;

    std::filesystem::path path( aFiles.front().ToStdString() );
    std::error_code ec;

    if( !m_filePath.empty() && std::filesystem::equivalent( path, m_filePath, ec ) )
        return true;

    if( !ConfirmSave() || !LoadFile( path ) )
        return false;

    SetModified( false );
    return true;
}


void MB_FRAME::Open()
{
    wxFileDialog dlg( this, _( "Open Multi-Board Document" ), wxEmptyString, wxEmptyString,
                      IsSchematic() ? _( "Multi-Board Schematic (*.kicad_mbsch)|*.kicad_mbsch" )
                                    : _( "Multi-Board Assembly (*.kicad_mbasm)|*.kicad_mbasm" ),
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST );

    if( dlg.ShowModal() == wxID_OK )
        OpenProjectFiles( { dlg.GetPath() } );
}


bool MB_FRAME::Save()
{
    auto path = m_filePath;

    if( path.empty() )
    {
        wxFileDialog dlg( this, _( "Save Multi-Board Document" ), wxEmptyString,
                          IsSchematic() ? "system.kicad_mbsch" : "assembly.kicad_mbasm",
                          IsSchematic() ? _( "Multi-Board Schematic (*.kicad_mbsch)|*.kicad_mbsch" )
                                        : _( "Multi-Board Assembly (*.kicad_mbasm)|*.kicad_mbasm" ),
                          wxFD_SAVE | wxFD_OVERWRITE_PROMPT );

        if( dlg.ShowModal() != wxID_OK )
            return false;

        path = dlg.GetPath().ToStdString();
    }

    if( !SaveFile( path ) )
        return false;

    SetModified( false );
    return true;
}

} // namespace MULTIBOARD
