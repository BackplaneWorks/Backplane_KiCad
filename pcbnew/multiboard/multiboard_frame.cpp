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

#include "multiboard_frame.h"
#include "multiboard_assembly_panel.h"
#include "multiboard_board.h"
#include "multiboard_canvas.h"
#include "multiboard_dialogs.h"
#include "multiboard_reports.h"

#include <bitmaps.h>
#include <reporter.h>

#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/statusbr.h>
#include <wx/textdlg.h>
#include <wx/toolbar.h>

#include <fstream>


namespace
{
enum
{
    ID_MB_ADD_MODULE = wxID_HIGHEST + 4100,
    ID_MB_ADD_CONNECTION,
    ID_MB_DELETE,
    ID_MB_IMPORT,
    ID_MB_UPDATE,
    ID_MB_CONNMGR,
    ID_MB_ERC,
    ID_MB_SHOW_SCH,
    ID_MB_SHOW_3D,
    ID_MB_CHECK_3D,
    ID_MB_EXPORT_STEP,
    ID_MB_EXPORT_NETLIST,
    ID_MB_EXPORT_BOM,
    ID_MB_ZOOM_FIT
};

MULTIBOARD_FRAME* g_frame = nullptr;
} // namespace


MULTIBOARD_FRAME* MULTIBOARD_FRAME::Find()
{
    return g_frame;
}


MULTIBOARD_FRAME::MULTIBOARD_FRAME( wxWindow* aParent, KIWAY* aKiway ) :
        wxFrame( aParent, wxID_ANY, _( "Multi-Board Design" ), wxDefaultPosition,
                 wxSize( 1500, 950 ), wxDEFAULT_FRAME_STYLE, wxT( "MultiboardFrame" ) ),
        m_kiway( aKiway ),
        m_cache( std::make_unique<MB_GEOMETRY_CACHE>() )
{
    g_frame = this;
    SetIcon( wxIcon( KiBitmapBundle( BITMAPS::icon_pcbnew_24 ).GetIcon( wxSize( 24, 24 ) ) ) );

    buildMenus();
    buildToolbar();

    auto* splitter = new wxSplitterWindow( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                           wxSP_LIVE_UPDATE | wxSP_3DSASH );
    splitter->SetMinimumPaneSize( 60 );
    splitter->SetSashGravity( 1.0 );

    m_book = new wxNotebook( splitter, wxID_ANY );
    m_canvas = new MB_SCHEMATIC_CANVAS( m_book );
    m_assemblyPanel = new MB_ASSEMBLY_PANEL( m_book );
    m_book->AddPage( m_canvas, _( "System Schematic" ), true );
    m_book->AddPage( m_assemblyPanel, _( "3D Assembly" ) );

    m_messages = new wxListCtrl( splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                 wxLC_REPORT | wxLC_SINGLE_SEL );
    m_messages->AppendColumn( _( "Severity" ), wxLIST_FORMAT_LEFT, 80 );
    m_messages->AppendColumn( _( "Check" ), wxLIST_FORMAT_LEFT, 190 );
    m_messages->AppendColumn( _( "Where" ), wxLIST_FORMAT_LEFT, 160 );
    m_messages->AppendColumn( _( "Description" ), wxLIST_FORMAT_LEFT, 1000 );

    splitter->SplitHorizontally( m_book, m_messages, -170 );

    auto* sizer = new wxBoxSizer( wxVERTICAL );
    sizer->Add( splitter, 1, wxEXPAND );
    SetSizer( sizer );

    CreateStatusBar( 2 );
    SetStatusWidths( 2, std::array<int, 2>{ -3, -2 }.data() );

    m_canvas->OnModified = [this]() { setModified(); };
    m_canvas->OnOpenConnection = [this]( const std::string& aUuid ) { ShowConnectionManager( aUuid ); };
    m_canvas->OnSelectionChanged = [this]()
    {
        if( !m_canvas->SelectedConnection().empty() )
        {
            if( MB_CONNECTION* c = m_system.FindConnection( m_canvas->SelectedConnection() ) )
            {
                SetStatusText( wxString::Format( _( "%s connection %s %s -> %s %s (double-click for "
                                                    "the Connection Manager)" ),
                                                 wxString::FromUTF8( MbConnectionTypeLabel( c->type ) ),
                                                 wxString::FromUTF8( c->from_module ),
                                                 wxString::FromUTF8( c->from_entry ),
                                                 wxString::FromUTF8( c->to_module ),
                                                 wxString::FromUTF8( c->to_entry ) ) );
            }
        }
        else if( const MB_MODULE* m = m_system.FindModule( m_canvas->SelectedModule() ) )
        {
            SetStatusText( wxString::Format( _( "Board module %s: %s, %zu board entries" ),
                                             wxString::FromUTF8( m->name ),
                                             wxString::FromUTF8( m->project ), m->entries.size() ) );
        }
    };

    m_assemblyPanel->OnModified = [this]() { setModified(); };
    m_assemblyPanel->OnStatus = [this]( const wxString& aText ) { SetStatusText( aText ); };

    m_book->Bind( wxEVT_NOTEBOOK_PAGE_CHANGED,
                  [this]( wxBookCtrlEvent& aEvent )
                  {
                      if( aEvent.GetSelection() == 1 && !m_assemblyLoaded && !m_systemPath.IsEmpty() )
                      {
                          m_assemblyLoaded = true;
                          CallAfter( [this]() { m_assemblyPanel->Rebuild( true ); } );
                      }

                      aEvent.Skip();
                  } );

    m_messages->Bind( wxEVT_LIST_ITEM_ACTIVATED, &MULTIBOARD_FRAME::onMessageActivated, this );
    Bind( wxEVT_CLOSE_WINDOW, &MULTIBOARD_FRAME::onClose, this );

    updateTitle();
}


MULTIBOARD_FRAME::~MULTIBOARD_FRAME()
{
    if( g_frame == this )
        g_frame = nullptr;
}


void MULTIBOARD_FRAME::buildMenus()
{
    auto* file = new wxMenu;
    file->Append( wxID_NEW, _( "&New Multi-Board Design...\tCtrl+N" ) );
    file->Append( wxID_OPEN, _( "&Open...\tCtrl+O" ) );
    file->Append( wxID_SAVE, _( "&Save\tCtrl+S" ) );
    file->AppendSeparator();
    file->Append( ID_MB_EXPORT_NETLIST, _( "Export System &Netlist..." ) );
    file->Append( ID_MB_EXPORT_BOM, _( "Export Connection &BOM..." ) );
    file->Append( ID_MB_EXPORT_STEP, _( "Export Assembly S&TEP...\tCtrl+Shift+X" ) );
    file->AppendSeparator();
    file->Append( wxID_CLOSE, _( "&Close\tCtrl+W" ) );

    auto* place = new wxMenu;
    place->Append( ID_MB_ADD_MODULE, _( "Add &Board Module...\tCtrl+Shift+A" ) );
    place->Append( ID_MB_ADD_CONNECTION, _( "Add &Connection...\tCtrl+Shift+C" ) );
    place->Append( ID_MB_DELETE, _( "&Delete Selection\tDel" ) );

    auto* design = new wxMenu;
    design->Append( ID_MB_IMPORT, _( "&Import Changes from Child Boards...\tCtrl+Shift+I" ) );
    design->Append( ID_MB_UPDATE, _( "&Update Child Boards...\tCtrl+Shift+P" ) );
    design->AppendSeparator();
    design->Append( ID_MB_CONNMGR, _( "Connection &Manager...\tCtrl+Shift+M" ) );
    design->Append( ID_MB_ERC, _( "Run Cross-Board &ERC\tCtrl+Shift+E" ) );

    auto* view = new wxMenu;
    view->Append( ID_MB_SHOW_SCH, _( "&System Schematic\tAlt+1" ) );
    view->Append( ID_MB_SHOW_3D, _( "&3D Assembly\tAlt+3" ) );
    view->Append( ID_MB_ZOOM_FIT, _( "Zoom to &Fit\tHome" ) );

    auto* assembly = new wxMenu;
    assembly->Append( ID_MB_CHECK_3D, _( "Check 3D &Interference\tCtrl+Shift+K" ) );
    assembly->Append( ID_MB_EXPORT_STEP, _( "Export Assembly S&TEP..." ) );

    auto* bar = new wxMenuBar;
    bar->Append( file, _( "&File" ) );
    bar->Append( place, _( "&Place" ) );
    bar->Append( design, _( "&Design" ) );
    bar->Append( view, _( "&View" ) );
    bar->Append( assembly, _( "&Assembly" ) );
    SetMenuBar( bar );

    Bind( wxEVT_MENU,
          [this]( wxCommandEvent& )
          {
              wxFileDialog dlg( this, _( "New Multi-Board Design" ), wxEmptyString, wxT( "system.kicad_mbsch" ),
                                _( "Multi-board system schematic (*.kicad_mbsch)|*.kicad_mbsch" ),
                                wxFD_SAVE | wxFD_OVERWRITE_PROMPT );

              if( dlg.ShowModal() == wxID_OK )
                  NewFile( dlg.GetPath() );
          },
          wxID_NEW );
    Bind( wxEVT_MENU,
          [this]( wxCommandEvent& )
          {
              wxFileDialog dlg( this, _( "Open Multi-Board Design" ), wxEmptyString, wxEmptyString,
                                _( "Multi-board designs (*.kicad_mbsch;*.kicad_mbasm)|*.kicad_mbsch;*.kicad_mbasm" ),
                                wxFD_OPEN | wxFD_FILE_MUST_EXIST );

              if( dlg.ShowModal() == wxID_OK )
                  OpenFile( dlg.GetPath() );
          },
          wxID_OPEN );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { save(); }, wxID_SAVE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { Close(); }, wxID_CLOSE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { onAddModule(); }, ID_MB_ADD_MODULE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { onAddConnection(); }, ID_MB_ADD_CONNECTION );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { onDeleteSelection(); }, ID_MB_DELETE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { ImportChanges(); }, ID_MB_IMPORT );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { UpdateChildBoards(); }, ID_MB_UPDATE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { ShowConnectionManager( m_canvas->SelectedConnection() ); },
          ID_MB_CONNMGR );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { RunErc(); }, ID_MB_ERC );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { ShowSchematicTab(); }, ID_MB_SHOW_SCH );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { ShowAssemblyTab(); }, ID_MB_SHOW_3D );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { m_canvas->ZoomToFit(); }, ID_MB_ZOOM_FIT );
    Bind( wxEVT_MENU,
          [this]( wxCommandEvent& )
          {
              ShowAssemblyTab();
              m_assemblyPanel->Rebuild( true );
          },
          ID_MB_CHECK_3D );
    Bind( wxEVT_MENU,
          [this]( wxCommandEvent& )
          {
              ShowAssemblyTab();
              m_assemblyPanel->ExportStep();
          },
          ID_MB_EXPORT_STEP );

    auto exportText = [this]( const wxString& aTitle, const wxString& aName, const wxString& aWildcard,
                              const std::string& aText )
    {
        wxFileDialog dlg( this, aTitle, wxEmptyString, aName, aWildcard, wxFD_SAVE | wxFD_OVERWRITE_PROMPT );

        if( dlg.ShowModal() == wxID_OK )
        {
            std::ofstream out( dlg.GetPath().ToStdString() );
            out << aText;
            SetStatusText( wxString::Format( _( "Wrote %s" ), dlg.GetPath() ) );
        }
    };

    Bind( wxEVT_MENU,
          [this, exportText]( wxCommandEvent& )
          {
              exportText( _( "Export System Netlist" ), wxT( "system.net" ),
                          _( "Netlist (*.net)|*.net" ), MbFormatNetlist( m_system ) );
          },
          ID_MB_EXPORT_NETLIST );
    Bind( wxEVT_MENU,
          [this, exportText]( wxCommandEvent& )
          {
              exportText( _( "Export Connection BOM" ), wxT( "connections_bom.csv" ),
                          _( "CSV files (*.csv)|*.csv" ), MbFormatBomCsv( m_system ) );
          },
          ID_MB_EXPORT_BOM );
}


void MULTIBOARD_FRAME::buildToolbar()
{
    wxToolBar* tb = CreateToolBar( wxTB_HORIZONTAL | wxTB_FLAT | wxTB_TEXT | wxTB_HORZ_LAYOUT );

    auto add = [&]( int aId, const wxString& aLabel, BITMAPS aBitmap, const wxString& aHelp )
    {
        tb->AddTool( aId, aLabel, KiBitmapBundle( aBitmap ), aHelp );
    };

    add( wxID_SAVE, _( "Save" ), BITMAPS::save, _( "Save the multi-board design" ) );
    tb->AddSeparator();
    add( ID_MB_ADD_MODULE, _( "Board Module" ), BITMAPS::add_hierarchical_subsheet,
         _( "Place a child board project on the system schematic" ) );
    add( ID_MB_ADD_CONNECTION, _( "Connection" ), BITMAPS::add_line,
         _( "Connect two board entries" ) );
    tb->AddSeparator();
    add( ID_MB_IMPORT, _( "Import Changes" ), BITMAPS::update_sch_from_pcb,
         _( "Import board entries and nets from the child boards" ) );
    add( ID_MB_UPDATE, _( "Update Child Boards" ), BITMAPS::update_pcb_from_sch,
         _( "Push system net names to the child boards" ) );
    add( ID_MB_CONNMGR, _( "Connection Manager" ), BITMAPS::netlist,
         _( "Show every inter-board pin connection" ) );
    add( ID_MB_ERC, _( "ERC" ), BITMAPS::erc, _( "Run the cross-board ERC" ) );
    tb->AddSeparator();
    add( ID_MB_SHOW_3D, _( "3D Assembly" ), BITMAPS::three_d, _( "Show the mated 3D assembly" ) );
    add( ID_MB_EXPORT_STEP, _( "Export STEP" ), BITMAPS::export_step,
         _( "Export the mated assembly as one STEP file" ) );
    tb->Realize();
}


void MULTIBOARD_FRAME::updateTitle()
{
    wxString title = _( "Multi-Board Design" );

    if( !m_systemPath.IsEmpty() )
    {
        title = ( m_modified ? wxT( "*" ) : wxString() ) + wxFileName( m_systemPath ).GetFullName()
                + wxT( " — " ) + title;
    }

    SetTitle( title );
}


void MULTIBOARD_FRAME::setModified()
{
    m_modified = true;
    updateTitle();
}


bool MULTIBOARD_FRAME::NewFile( const wxString& aPath )
{
    MB_SYSTEM sys;
    sys.name = wxFileName( aPath ).GetName().ToStdString();

    try
    {
        sys.Save( aPath.ToStdString() );
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "New Multi-Board Design" ), wxOK | wxICON_ERROR, this );
        return false;
    }

    return OpenFile( aPath );
}


bool MULTIBOARD_FRAME::OpenFile( const wxString& aPath )
{
    wxFileName fn( aPath );
    fn.MakeAbsolute();

    try
    {
        if( fn.GetExt() == wxT( "kicad_mbasm" ) )
        {
            m_assemblyPath = fn.GetFullPath();
            m_assembly = MB_ASSEMBLY::Load( m_assemblyPath.ToStdString() );
            m_systemPath = wxString::FromUTF8( m_assembly.SystemPath().string() );
        }
        else
        {
            m_systemPath = fn.GetFullPath();
            wxFileName asmFn( fn );
            asmFn.SetExt( wxT( "kicad_mbasm" ) );
            m_assemblyPath = asmFn.GetFullPath();

            if( asmFn.FileExists() )
            {
                m_assembly = MB_ASSEMBLY::Load( m_assemblyPath.ToStdString() );
            }
            else
            {
                m_assembly = MB_ASSEMBLY();
                m_assembly.system = fn.GetFullName().ToStdString();
                m_assembly.base_directory = fn.GetPath().ToStdString();
            }
        }

        m_system = MB_SYSTEM::Load( m_systemPath.ToStdString() );
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::Format( _( "Cannot open %s:\n%s" ), aPath, wxString::FromUTF8( e.what() ) ),
                      _( "Multi-Board Design" ), wxOK | wxICON_ERROR, this );
        return false;
    }

    m_modified = false;
    m_assemblyLoaded = false;
    reloadLive();
    m_canvas->SetSystem( &m_system );
    m_assemblyPanel->SetDesign( &m_system, &m_assembly, &m_live, m_cache.get() );
    RunErc();
    updateTitle();
    SetStatusText( wxString::Format( _( "Opened %s: %zu boards, %zu connections" ), m_systemPath,
                                     m_system.modules.size(), m_system.connections.size() ) );

    if( m_book->GetSelection() == 1 )
    {
        m_assemblyLoaded = true;
        m_assemblyPanel->Rebuild( true );
    }

    return true;
}


void MULTIBOARD_FRAME::reloadLive()
{
    wxBusyCursor busy;
    m_live = MbLoadLive( m_system );
}


bool MULTIBOARD_FRAME::save()
{
    if( m_systemPath.IsEmpty() )
        return false;

    try
    {
        m_system.Save( m_systemPath.ToStdString() );

        if( !m_assembly.boards.empty() || !m_assembly.mates.empty() || wxFileExists( m_assemblyPath ) )
            m_assembly.Save( m_assemblyPath.ToStdString() );
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Save" ), wxOK | wxICON_ERROR, this );
        return false;
    }

    m_modified = false;
    updateTitle();
    SetStatusText( wxString::Format( _( "Saved %s" ), m_systemPath ) );
    return true;
}


void MULTIBOARD_FRAME::refreshAll()
{
    m_canvas->SetSystem( &m_system );
    RunErc();
}


void MULTIBOARD_FRAME::RunErc()
{
    m_erc = MbRunErc( m_system, &m_live );

    // Physical check of every connector mate in the 3D assembly (pins meeting their mapped pin).
    if( !m_assembly.mates.empty() )
    {
        MB_RESOLVED_ASSEMBLY resolved = MbResolveAssembly( m_assembly, m_system, m_live );
        std::vector<MB_ERC_ITEM> mates = MbCheckMatePins( resolved, m_assembly, m_system, m_live );
        m_erc.insert( m_erc.begin(), mates.begin(), mates.end() );
    }

    m_canvas->SetErc( m_erc );
    fillMessages();

    int errors = 0;

    for( const MB_ERC_ITEM& item : m_erc )
        errors += item.severity == MB_SEVERITY::ERROR;

    SetStatusText( wxString::Format( _( "ERC: %d errors, %d warnings" ), errors,
                                     int( m_erc.size() ) - errors ),
                   1 );
}


void MULTIBOARD_FRAME::fillMessages()
{
    m_messages->DeleteAllItems();
    long row = 0;

    for( const MB_ERC_ITEM& item : m_erc )
    {
        const bool error = item.severity == MB_SEVERITY::ERROR;
        m_messages->InsertItem( row, error ? _( "Error" ) : _( "Warning" ) );
        m_messages->SetItem( row, 1, wxString::FromUTF8( MbErcCodeTitle( item.code ) ) );
        m_messages->SetItem( row, 2, wxString::FromUTF8( item.module + ( item.entry.empty() ? "" : " " + item.entry )
                                                         + ( item.pin.empty() ? "" : "." + item.pin ) ) );
        m_messages->SetItem( row, 3, wxString::FromUTF8( item.message ) );
        m_messages->SetItemBackgroundColour( row, error ? wxColour( 255, 222, 222 )
                                                        : wxColour( 255, 241, 214 ) );
        row++;
    }

    if( row == 0 )
    {
        m_messages->InsertItem( 0, _( "OK" ) );
        m_messages->SetItem( 0, 3, _( "Cross-board ERC found no problems." ) );
    }
}


void MULTIBOARD_FRAME::onMessageActivated( wxListEvent& aEvent )
{
    const long row = aEvent.GetIndex();

    if( row < 0 || row >= long( m_erc.size() ) )
        return;

    const MB_ERC_ITEM& item = m_erc[row];
    ShowSchematicTab();

    if( !item.connection.empty() )
    {
        m_canvas->SelectConnection( item.connection );
        ShowConnectionManager( item.connection );
    }
    else
    {
        m_canvas->SelectModule( item.module );
    }
}


void MULTIBOARD_FRAME::ShowSchematicTab()
{
    m_book->SetSelection( 0 );
}


void MULTIBOARD_FRAME::ShowAssemblyTab()
{
    m_book->SetSelection( 1 );

    if( !m_assemblyLoaded && !m_systemPath.IsEmpty() )
    {
        m_assemblyLoaded = true;
        m_assemblyPanel->Rebuild( true );
    }
}


void MULTIBOARD_FRAME::ShowConnectionManager( const std::string& aFocus )
{
    DIALOG_MB_CONNECTION_MANAGER dlg( this, m_system, &m_live, aFocus );
    dlg.OnImportChanges = [this]() { ImportChanges(); };
    dlg.OnUpdateChildren = [this]() { UpdateChildBoards(); };
    dlg.ShowModal();

    if( dlg.Modified() )
        setModified();

    refreshAll();
}


void MULTIBOARD_FRAME::ImportChanges()
{
    reloadLive();
    std::vector<MB_ECO_ACTION> actions = MbPlanImport( m_system, m_live );

    DIALOG_MB_ECO dlg( this, _( "Import Changes from Child Boards" ),
                       wxString::Format( _( "%zu change(s) found between the child boards and the "
                                            "system schematic snapshot:" ),
                                         actions.size() ),
                       actions,
                       [this]( const std::vector<MB_ECO_ACTION>& aActions )
                       {
                           const int n = MbApplyImport( m_system, m_live, aActions );
                           setModified();
                           refreshAll();
                           return wxString::Format( _( "Applied %d change(s) to the system schematic." ), n );
                       } );
    dlg.ShowModal();
}


void MULTIBOARD_FRAME::UpdateChildBoards()
{
    std::vector<MB_ECO_ACTION> actions = MbPlanUpdateChildren( m_system );

    DIALOG_MB_ECO dlg( this, _( "Update Child Boards" ),
                       wxString::Format( _( "%zu change(s) will be written to the child .kicad_pcb "
                                            "files so every connection carries one signal name:" ),
                                         actions.size() ),
                       actions,
                       [this]( const std::vector<MB_ECO_ACTION>& aActions )
                       {
                           WX_STRING_REPORTER reporter;
                           int                n = 0;

                           try
                           {
                               n = MbApplyUpdateChildren( m_system, aActions, &reporter );
                           }
                           catch( const std::exception& e )
                           {
                               reporter.Report( wxString::FromUTF8( e.what() ), RPT_SEVERITY_ERROR );
                           }

                           reloadLive();
                           m_cache = std::make_unique<MB_GEOMETRY_CACHE>();
                           m_assemblyPanel->SetDesign( &m_system, &m_assembly, &m_live, m_cache.get() );

                           // The view holds meshes from the old cache: rebuild it now.
                           if( m_assemblyLoaded )
                               m_assemblyPanel->Rebuild( true );
                           setModified();
                           refreshAll();
                           return wxString::Format( _( "Applied %d change(s).\n" ), n )
                                  + reporter.GetMessages()
                                  + _( "\nRun Tools > Update Schematic from PCB in each child project "
                                       "to back-annotate the renamed nets." );
                       } );
    dlg.ShowModal();
}


void MULTIBOARD_FRAME::onAddModule()
{
    if( m_systemPath.IsEmpty() )
        return;

    wxFileDialog dlg( this, _( "Add Board Module" ), wxFileName( m_systemPath ).GetPath(), wxEmptyString,
                      _( "KiCad projects (*.kicad_pro)|*.kicad_pro" ), wxFD_OPEN | wxFD_FILE_MUST_EXIST );

    if( dlg.ShowModal() != wxID_OK )
        return;

    wxString name = wxGetTextFromUser( _( "Board module designator:" ), _( "Add Board Module" ),
                                       wxFileName( dlg.GetPath() ).GetName().Upper(), this );

    if( name.IsEmpty() )
        return;

    if( m_system.FindModule( name.ToStdString() ) )
    {
        wxMessageBox( _( "A board module with that name already exists." ), _( "Add Board Module" ),
                      wxOK | wxICON_WARNING, this );
        return;
    }

    try
    {
        m_system.modules.push_back( MbCreateModule( m_system, dlg.GetPath().ToStdString(), name.ToStdString() ) );
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Add Board Module" ), wxOK | wxICON_ERROR, this );
        return;
    }

    reloadLive();
    setModified();
    refreshAll();
}


void MULTIBOARD_FRAME::onAddConnection()
{
    DIALOG_MB_ADD_CONNECTION dlg( this, m_system );

    if( dlg.ShowModal() != wxID_OK )
        return;

    MB_CONNECTION c = dlg.Connection();

    if( c.from_module.empty() || c.to_module.empty() || c.from_module == c.to_module )
    {
        wxMessageBox( _( "Pick two board entries on different boards." ), _( "Add Connection" ),
                      wxOK | wxICON_WARNING, this );
        return;
    }

    m_system.connections.push_back( c );
    setModified();
    refreshAll();
    m_canvas->SelectConnection( c.uuid );
}


void MULTIBOARD_FRAME::onDeleteSelection()
{
    const std::string conn = m_canvas->SelectedConnection();
    const std::string module = m_canvas->SelectedModule();

    if( !conn.empty() )
    {
        std::erase_if( m_system.connections, [&]( const MB_CONNECTION& c ) { return c.uuid == conn; } );
    }
    else if( !module.empty() )
    {
        std::erase_if( m_system.connections, [&]( const MB_CONNECTION& c )
                       { return c.from_module == module || c.to_module == module; } );
        std::erase_if( m_system.modules, [&]( const MB_MODULE& m ) { return m.name == module; } );
        std::erase_if( m_assembly.mates, [&]( const MB_MATE& m )
                       { return m.fixed_module == module || m.moving_module == module; } );
    }
    else
    {
        return;
    }

    m_canvas->SelectConnection( {} );
    setModified();
    refreshAll();
}


void MULTIBOARD_FRAME::onClose( wxCloseEvent& aEvent )
{
    if( m_modified && aEvent.CanVeto() )
    {
        const int answer = wxMessageBox( _( "Save changes to the multi-board design before closing?" ),
                                         _( "Multi-Board Design" ), wxYES_NO | wxCANCEL | wxICON_QUESTION,
                                         this );

        if( answer == wxCANCEL )
        {
            aEvent.Veto();
            return;
        }

        if( answer == wxYES && !save() )
        {
            aEvent.Veto();
            return;
        }
    }

    Destroy();
}
