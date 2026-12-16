/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "openems_simulator_frame.h"

#include "openems_csxcad_xml.h"
#include "openems_gpu_backend.h"
#include "panel_openems_settings.h"

#include <bitmaps.h>
#include <board.h>
#include <board_connected_item.h>
#include <dialog_shim.h>
#include <eda_item.h>
#include <kiway.h>
#include <lset.h>
#include <pcb_edit_frame.h>
#include <pcbnew_settings.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>
#include <tool/tool_manager.h>
#include <tools/pcb_selection_tool.h>
#include <widgets/mathplot.h>

#include <wx/aui/auibar.h>
#include <wx/aui/auibook.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/checklst.h>
#include <wx/choice.h>
#include <wx/filedlg.h>
#include <wx/gauge.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/notebook.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace OPENEMS
{

wxDEFINE_EVENT( EVT_OPENEMS_LOG, wxCommandEvent );
wxDEFINE_EVENT( EVT_OPENEMS_PROGRESS, wxCommandEvent );
wxDEFINE_EVENT( EVT_OPENEMS_FINISHED, wxCommandEvent );

enum
{
    ID_OPENEMS_RUN = wxID_HIGHEST + 4100,
    ID_OPENEMS_STOP,
    ID_OPENEMS_SETTINGS,
    ID_OPENEMS_SYNC_SELECTION,
    ID_OPENEMS_AUTO_PORTS,
    ID_OPENEMS_EXPORT_XML,
    ID_OPENEMS_EXPORT_TOUCHSTONE,
    ID_OPENEMS_SAVE_SETUP,
    ID_OPENEMS_LOAD_SETUP,
    ID_OPENEMS_ZOOM_FIT,
    ID_OPENEMS_TOGGLE_SIDE,
    ID_OPENEMS_TOGGLE_CONSOLE
};


/**
 * Small modal dialog for adding or editing a lumped / microstrip EM port.
 */
class DIALOG_OPENEMS_PORT : public DIALOG_SHIM
{
public:
    DIALOG_OPENEMS_PORT( wxWindow* aParent, PORT_CONFIG& aPort, const BOARD_EM_MODEL& aModel ) :
            DIALOG_SHIM( aParent, wxID_ANY, _( "Edit EM Simulation Port" ), wxDefaultPosition,
                         wxDefaultSize, wxDEFAULT_DIALOG_STYLE ),
            m_port( aPort )
    {
        for( const STACKUP_LAYER& sl : aModel.stackup )
        {
            if( sl.kind == STACKUP_LAYER::KIND::COPPER )
                m_copperLayers.push_back( sl.layerId );
        }

        if( m_copperLayers.empty() )
            m_copperLayers = { F_Cu, B_Cu };

        wxBoxSizer*      root = new wxBoxSizer( wxVERTICAL );
        wxFlexGridSizer* grid = new wxFlexGridSizer( 2, 6, 10 );
        grid->AddGrowableCol( 1, 1 );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Port name:" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_txtName = new wxTextCtrl( this, wxID_ANY, wxString::FromUTF8( aPort.name ) );
        grid->Add( m_txtName, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Port type:" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_choiceType = new wxChoice( this, wxID_ANY );
        m_choiceType->Append( _( "Lumped Port" ) );
        m_choiceType->Append( _( "Microstrip (MSL) Port" ) );
        m_choiceType->SetSelection( static_cast<int>( aPort.type ) );
        grid->Add( m_choiceType, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Position X (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_spinX = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                        wxSP_ARROW_KEYS, -2000.0, 2000.0, aPort.xMm, 0.1 );
        m_spinX->SetDigits( 3 );
        grid->Add( m_spinX, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Position Y (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_spinY = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                        wxSP_ARROW_KEYS, -2000.0, 2000.0, aPort.yMm, 0.1 );
        m_spinY->SetDigits( 3 );
        grid->Add( m_spinY, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Width X (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_spinW = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                        wxSP_ARROW_KEYS, 0.1, 50.0, aPort.widthMm, 0.1 );
        m_spinW->SetDigits( 3 );
        grid->Add( m_spinW, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Length Y (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_spinL = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                        wxSP_ARROW_KEYS, 0.1, 50.0, aPort.lengthMm, 0.1 );
        m_spinL->SetDigits( 3 );
        grid->Add( m_spinL, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Signal layer:" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_choiceSigLayer = new wxChoice( this, wxID_ANY );
        int sigSel       = 0;
        for( size_t i = 0; i < m_copperLayers.size(); ++i )
        {
            m_choiceSigLayer->Append( LSET::Name( m_copperLayers[i] ) );
            if( m_copperLayers[i] == aPort.signalLayer )
                sigSel = static_cast<int>( i );
        }
        m_choiceSigLayer->SetSelection( sigSel );
        grid->Add( m_choiceSigLayer, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Reference layer:" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_choiceRefLayer = new wxChoice( this, wxID_ANY );
        int refSel       = static_cast<int>( m_copperLayers.size() ) - 1;
        for( size_t i = 0; i < m_copperLayers.size(); ++i )
        {
            m_choiceRefLayer->Append( LSET::Name( m_copperLayers[i] ) );
            if( m_copperLayers[i] == aPort.referenceLayer )
                refSel = static_cast<int>( i );
        }
        m_choiceRefLayer->SetSelection( refSel );
        grid->Add( m_choiceRefLayer, 1, wxEXPAND );

        grid->Add( new wxStaticText( this, wxID_ANY, _( "Reference impedance (\u03A9):" ) ), 0, wxALIGN_CENTER_VERTICAL );
        m_spinZ0 = new wxSpinCtrlDouble( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                         wxSP_ARROW_KEYS, 1.0, 1000.0, aPort.impedanceOhm, 5.0 );
        m_spinZ0->SetDigits( 1 );
        grid->Add( m_spinZ0, 1, wxEXPAND );

        grid->AddSpacer( 1 );
        m_chkActive = new wxCheckBox( this, wxID_ANY, _( "Active excitation port (TX)" ) );
        m_chkActive->SetValue( aPort.active );
        grid->Add( m_chkActive, 1, wxEXPAND );

        root->Add( grid, 1, wxEXPAND | wxALL, 10 );
        root->Add( CreateStdDialogButtonSizer( wxOK | wxCANCEL ), 0, wxEXPAND | wxALL, 8 );
        SetSizerAndFit( root );
        CentreOnParent();
    }

    bool TransferDataFromWindow() override
    {
        m_port.name         = m_txtName->GetValue().ToStdString();
        m_port.type         = static_cast<PORT_TYPE>( std::max( 0, m_choiceType->GetSelection() ) );
        m_port.xMm          = m_spinX->GetValue();
        m_port.yMm          = m_spinY->GetValue();
        m_port.widthMm      = m_spinW->GetValue();
        m_port.lengthMm     = m_spinL->GetValue();
        m_port.signalLayer  = m_copperLayers[std::max( 0, m_choiceSigLayer->GetSelection() )];
        m_port.referenceLayer = m_copperLayers[std::max( 0, m_choiceRefLayer->GetSelection() )];
        m_port.impedanceOhm = m_spinZ0->GetValue();
        m_port.active       = m_chkActive->GetValue();
        return true;
    }

private:
    PORT_CONFIG&              m_port;
    std::vector<PCB_LAYER_ID> m_copperLayers;
    wxTextCtrl*               m_txtName        = nullptr;
    wxChoice*                 m_choiceType     = nullptr;
    wxSpinCtrlDouble*         m_spinX          = nullptr;
    wxSpinCtrlDouble*         m_spinY          = nullptr;
    wxSpinCtrlDouble*         m_spinW          = nullptr;
    wxSpinCtrlDouble*         m_spinL          = nullptr;
    wxChoice*                 m_choiceSigLayer = nullptr;
    wxChoice*                 m_choiceRefLayer = nullptr;
    wxSpinCtrlDouble*         m_spinZ0         = nullptr;
    wxCheckBox*               m_chkActive      = nullptr;
};


OPENEMS_SIMULATOR_FRAME::OPENEMS_SIMULATOR_FRAME( KIWAY* aKiway, wxWindow* aParent ) :
        KIWAY_PLAYER( aKiway, aParent, FRAME_PCB_EM_SIMULATOR, _( "EM Simulator (openEMS)" ),
                      wxDefaultPosition, wxSize( 1240, 820 ), wxDEFAULT_FRAME_STYLE,
                      wxT( "openems_simulator" ), pcbIUScale )
{
    wxIcon icon;
    icon.CopyFromBitmap( KiBitmap( BITMAPS::simulator ) );
    SetIcon( icon );

    SetMinSize( wxSize( 900, 620 ) );
    m_auimgr.SetManagedWindow( this );

    buildMenuBar();
    buildToolBar();
    buildAuiPanes();

    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onRun, this, ID_OPENEMS_RUN );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onStop, this, ID_OPENEMS_STOP );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onSettings, this, ID_OPENEMS_SETTINGS );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onSyncSelection, this, ID_OPENEMS_SYNC_SELECTION );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onAutoPorts, this, ID_OPENEMS_AUTO_PORTS );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onExportXml, this, ID_OPENEMS_EXPORT_XML );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onExportTouchstone, this, ID_OPENEMS_EXPORT_TOUCHSTONE );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onSaveSetup, this, ID_OPENEMS_SAVE_SETUP );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onLoadSetup, this, ID_OPENEMS_LOAD_SETUP );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onZoomFit, this, ID_OPENEMS_ZOOM_FIT );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onToggleSidePane, this, ID_OPENEMS_TOGGLE_SIDE );
    Bind( wxEVT_MENU, &OPENEMS_SIMULATOR_FRAME::onToggleConsolePane, this, ID_OPENEMS_TOGGLE_CONSOLE );
    Bind( wxEVT_MENU,
          [this]( wxCommandEvent& ) { Close(); },
          wxID_CLOSE );

    Bind( EVT_OPENEMS_LOG, &OPENEMS_SIMULATOR_FRAME::onWorkerLog, this );
    Bind( EVT_OPENEMS_PROGRESS, &OPENEMS_SIMULATOR_FRAME::onWorkerProgress, this );
    Bind( EVT_OPENEMS_FINISHED, &OPENEMS_SIMULATOR_FRAME::onWorkerFinished, this );
    Bind( wxEVT_CLOSE_WINDOW, &OPENEMS_SIMULATOR_FRAME::onCloseWindow, this );
    m_auimgr.Bind( wxEVT_AUI_PANE_CLOSE, &OPENEMS_SIMULATOR_FRAME::onAuiPaneClose, this );
    Bind( wxEVT_CHAR_HOOK,
          [this]( wxKeyEvent& aEvt )
          {
              if( aEvt.GetKeyCode() == WXK_F5 && !m_running.load() )
              {
                  StartSimulation();
                  return;
              }
              aEvt.Skip();
          } );

    refreshBackendBadge();
    SyncFromBoard( false );
    updatePlots();
    updateRunningStateUi( false );
}


OPENEMS_SIMULATOR_FRAME::~OPENEMS_SIMULATOR_FRAME()
{
    m_cancelRequested.store( true );

    if( m_worker.joinable() )
        m_worker.join();

    m_auimgr.UnInit();
}


void OPENEMS_SIMULATOR_FRAME::buildMenuBar()
{
    wxMenuBar* menuBar = new wxMenuBar();

    wxMenu* fileMenu = new wxMenu();
    fileMenu->Append( ID_OPENEMS_LOAD_SETUP, _( "&Open EM Setup (.kicad_ems)..." ) );
    fileMenu->Append( ID_OPENEMS_SAVE_SETUP, _( "&Save EM Setup (.kicad_ems)\tCtrl+S" ) );
    fileMenu->AppendSeparator();
    fileMenu->Append( ID_OPENEMS_EXPORT_XML, _( "Export openEMS &CSXCAD XML..." ) );
    fileMenu->Append( ID_OPENEMS_EXPORT_TOUCHSTONE, _( "Export &Touchstone (.sNp)..." ) );
    fileMenu->AppendSeparator();
    fileMenu->Append( wxID_CLOSE, _( "&Close\tCtrl+W" ) );
    menuBar->Append( fileMenu, _( "&File" ) );

    wxMenu* viewMenu = new wxMenu();
    viewMenu->AppendCheckItem( ID_OPENEMS_TOGGLE_SIDE, _( "Show &Setup && Signals Panel" ) )->Check( true );
    viewMenu->AppendCheckItem( ID_OPENEMS_TOGGLE_CONSOLE, _( "Show Output &Console" ) )->Check( true );
    viewMenu->AppendSeparator();
    viewMenu->Append( ID_OPENEMS_ZOOM_FIT, _( "&Zoom Fit Plots\tHome" ) );
    menuBar->Append( viewMenu, _( "&View" ) );

    wxMenu* simMenu = new wxMenu();
    simMenu->Append( ID_OPENEMS_RUN, _( "&Run EM Simulation\tF5" ) );
    simMenu->Append( ID_OPENEMS_STOP, _( "&Stop Simulation\tEsc" ) );
    simMenu->AppendSeparator();
    simMenu->Append( ID_OPENEMS_SYNC_SELECTION, _( "Sync &Selected PCB Items" ) );
    simMenu->Append( ID_OPENEMS_AUTO_PORTS, _( "&Auto-Detect Ports" ) );
    simMenu->AppendSeparator();
    simMenu->Append( ID_OPENEMS_SETTINGS, _( "Simulation &Settings (CPU / GPU)..." ) );
    menuBar->Append( simMenu, _( "&Simulation" ) );

    SetMenuBar( menuBar );
}


void OPENEMS_SIMULATOR_FRAME::buildToolBar()
{
    m_toolbar = new wxAuiToolBar( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                  wxAUI_TB_DEFAULT_STYLE | wxAUI_TB_TEXT | wxAUI_TB_HORZ_TEXT );

    m_toolbar->AddTool( ID_OPENEMS_RUN, _( "Run" ), KiBitmap( BITMAPS::sim_run ),
                        _( "Run 3D FDTD EM simulation on configured CPU/GPU backend (F5)" ) );
    m_toolbar->AddTool( ID_OPENEMS_STOP, _( "Stop" ), KiBitmap( BITMAPS::sim_stop ),
                        _( "Stop running EM simulation" ) );
    m_toolbar->AddSeparator();

    m_toolbar->AddTool( ID_OPENEMS_SYNC_SELECTION, _( "Sync Selection" ), KiBitmap( BITMAPS::refresh ),
                        _( "Capture currently selected items from Pcbnew" ) );
    m_toolbar->AddTool( ID_OPENEMS_AUTO_PORTS, _( "Auto Ports" ), KiBitmap( BITMAPS::sim_probe ),
                        _( "Auto-detect 50-ohm ports on selected tracks/pads" ) );
    m_toolbar->AddSeparator();

    m_toolbar->AddTool( ID_OPENEMS_SETTINGS, _( "Settings" ), KiBitmap( BITMAPS::preference ),
                        _( "Configure CPU/GPU compute acceleration, mesh, boundaries, and frequency sweep" ) );
    m_toolbar->AddSeparator();

    m_toolbar->AddTool( ID_OPENEMS_EXPORT_XML, _( "Export XML" ), KiBitmap( BITMAPS::export_file ),
                        _( "Export openEMS CSXCAD XML model" ) );
    m_toolbar->AddTool( ID_OPENEMS_EXPORT_TOUCHSTONE, _( "Export .sNp" ), KiBitmap( BITMAPS::save ),
                        _( "Export S-parameters as Touchstone (.s1p / .s2p)" ) );
    m_toolbar->AddTool( ID_OPENEMS_ZOOM_FIT, _( "Fit" ), KiBitmap( BITMAPS::zoom_fit_in_page ),
                        _( "Zoom plots to fit all curves" ) );
    m_toolbar->AddSeparator();

    m_choiceQuickBackend = new wxChoice( m_toolbar, wxID_ANY );
    m_choiceQuickBackend->Append( _( "CPU (Single-thread)" ) );
    m_choiceQuickBackend->Append( _( "CPU (Multi-thread)" ) );
    m_choiceQuickBackend->Append( _( "GPU Accelerated (OpenCL)" ) );
    m_choiceQuickBackend->Append( _( "External openEMS CLI" ) );
    m_choiceQuickBackend->SetToolTip( _( "Quick switch compute acceleration backend" ) );
    m_choiceQuickBackend->Bind( wxEVT_CHOICE, &OPENEMS_SIMULATOR_FRAME::onQuickBackendChanged, this );
    m_toolbar->AddControl( m_choiceQuickBackend, _( "Compute Backend" ) );

    m_toolbar->Realize();
}


wxWindow* OPENEMS_SIMULATOR_FRAME::buildSideNotebook( wxWindow* aParent )
{
    m_sideNotebook = new wxNotebook( aParent, wxID_ANY );

    // --- Tab 1: Setup & Ports ---
    wxPanel*    setupPanel = new wxPanel( m_sideNotebook );
    wxBoxSizer* setupSizer = new wxBoxSizer( wxVERTICAL );

    wxStaticBoxSizer* scopeBox = new wxStaticBoxSizer( wxVERTICAL, setupPanel, _( "Simulation Scope" ) );
    m_choiceScope              = new wxChoice( scopeBox->GetStaticBox(), wxID_ANY );
    m_choiceScope->Append( _( "Full Board" ) );
    m_choiceScope->Append( _( "Selected PCB Items" ) );
    m_choiceScope->Append( _( "Selected Nets" ) );
    m_choiceScope->SetSelection( 0 );
    m_choiceScope->Bind( wxEVT_CHOICE, &OPENEMS_SIMULATOR_FRAME::onScopeChanged, this );
    scopeBox->Add( m_choiceScope, 0, wxEXPAND | wxALL, 4 );

    m_lblScopeSummary = new wxStaticText( scopeBox->GetStaticBox(), wxID_ANY, wxEmptyString );
    scopeBox->Add( m_lblScopeSummary, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4 );
    setupSizer->Add( scopeBox, 0, wxEXPAND | wxALL, 4 );

    wxStaticBoxSizer* portsBox = new wxStaticBoxSizer( wxVERTICAL, setupPanel, _( "EM Ports (50 \u03A9)" ) );
    m_listPorts = new wxListCtrl( portsBox->GetStaticBox(), wxID_ANY, wxDefaultPosition, wxSize( -1, 140 ),
                                  wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES );
    m_listPorts->AppendColumn( _( "Port" ), wxLIST_FORMAT_LEFT, 112 );
    m_listPorts->AppendColumn( _( "Role" ), wxLIST_FORMAT_LEFT, 42 );
    m_listPorts->AppendColumn( _( "Layer" ), wxLIST_FORMAT_LEFT, 46 );
    m_listPorts->AppendColumn( _( "Pos (mm)" ), wxLIST_FORMAT_LEFT, 112 );
    m_listPorts->AppendColumn( _( "Z0" ), wxLIST_FORMAT_RIGHT, 36 );
    portsBox->Add( m_listPorts, 1, wxEXPAND | wxALL, 4 );

    wxBoxSizer* portBtns = new wxBoxSizer( wxHORIZONTAL );
    m_btnAddPort         = new wxButton( portsBox->GetStaticBox(), wxID_ANY, _( "Add" ), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT );
    m_btnEditPort        = new wxButton( portsBox->GetStaticBox(), wxID_ANY, _( "Edit" ), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT );
    m_btnRemovePort      = new wxButton( portsBox->GetStaticBox(), wxID_ANY, _( "Remove" ), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT );
    m_btnAutoPorts       = new wxButton( portsBox->GetStaticBox(), wxID_ANY, _( "Auto" ), wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT );
    portBtns->Add( m_btnAddPort, 0, wxRIGHT, 4 );
    portBtns->Add( m_btnEditPort, 0, wxRIGHT, 4 );
    portBtns->Add( m_btnRemovePort, 0, wxRIGHT, 4 );
    portBtns->AddStretchSpacer( 1 );
    portBtns->Add( m_btnAutoPorts, 0 );
    portsBox->Add( portBtns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4 );
    setupSizer->Add( portsBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4 );

    wxStaticBoxSizer* itemsBox = new wxStaticBoxSizer( wxVERTICAL, setupPanel, _( "Extracted PCB Items" ) );
    m_listItems = new wxListCtrl( itemsBox->GetStaticBox(), wxID_ANY, wxDefaultPosition, wxSize( -1, 140 ),
                                  wxLC_REPORT | wxLC_HRULES );
    m_listItems->AppendColumn( _( "Type" ), wxLIST_FORMAT_LEFT, 56 );
    m_listItems->AppendColumn( _( "Item" ), wxLIST_FORMAT_LEFT, 100 );
    m_listItems->AppendColumn( _( "Layer" ), wxLIST_FORMAT_LEFT, 54 );
    m_listItems->AppendColumn( _( "Net" ), wxLIST_FORMAT_LEFT, 90 );
    itemsBox->Add( m_listItems, 1, wxEXPAND | wxALL, 4 );
    setupSizer->Add( itemsBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4 );

    setupPanel->SetSizer( setupSizer );
    m_sideNotebook->AddPage( setupPanel, _( "Setup && Ports" ) );

    m_btnAddPort->Bind( wxEVT_BUTTON, &OPENEMS_SIMULATOR_FRAME::onAddPort, this );
    m_btnEditPort->Bind( wxEVT_BUTTON, &OPENEMS_SIMULATOR_FRAME::onEditPort, this );
    m_btnRemovePort->Bind( wxEVT_BUTTON, &OPENEMS_SIMULATOR_FRAME::onRemovePort, this );
    m_btnAutoPorts->Bind( wxEVT_BUTTON, &OPENEMS_SIMULATOR_FRAME::onAutoPorts, this );

    // --- Tab 2: Signals & RF Metrics ---
    wxPanel*    sigPanel = new wxPanel( m_sideNotebook );
    wxBoxSizer* sigSizer = new wxBoxSizer( wxVERTICAL );

    wxStaticBoxSizer* traceBox = new wxStaticBoxSizer( wxVERTICAL, sigPanel, _( "Plotted Signals" ) );
    wxArrayString     sigs;
    sigs.Add( _( "S11 Return Loss (dB)" ) );
    sigs.Add( _( "S21 Insertion Loss (dB)" ) );
    sigs.Add( _( "S12 Reverse Isolation (dB)" ) );
    sigs.Add( _( "S22 Output Return Loss (dB)" ) );
    sigs.Add( _( "|Z11| Input Impedance (\u03A9)" ) );
    sigs.Add( _( "V1(t) Port 1 Voltage (V)" ) );
    sigs.Add( _( "V2(t) Port 2 Voltage (V)" ) );
    sigs.Add( _( "\u2220S11 / \u2220S21 Phase (deg)" ) );

    m_checkSignals = new wxCheckListBox( traceBox->GetStaticBox(), wxID_ANY, wxDefaultPosition, wxDefaultSize, sigs );
    m_checkSignals->Check( 0, true );
    m_checkSignals->Check( 1, true );
    m_checkSignals->Check( 2, false );
    m_checkSignals->Check( 3, false );
    m_checkSignals->Check( 4, true );
    m_checkSignals->Check( 5, true );
    m_checkSignals->Check( 6, true );
    m_checkSignals->Check( 7, true );
    m_checkSignals->Bind( wxEVT_CHECKLISTBOX, &OPENEMS_SIMULATOR_FRAME::onSignalToggle, this );
    traceBox->Add( m_checkSignals, 1, wxEXPAND | wxALL, 4 );
    sigSizer->Add( traceBox, 1, wxEXPAND | wxALL, 4 );

    wxStaticBoxSizer* metricBox = new wxStaticBoxSizer( wxVERTICAL, sigPanel, _( "Simulation Telemetry" ) );
    m_lblMetrics = new wxStaticText( metricBox->GetStaticBox(), wxID_ANY,
                                     _( "Run simulation to compute S-parameters, impedance, and GPU/CPU throughput." ) );
    m_lblMetrics->Wrap( 305 );
    m_lblMetrics->SetMinSize( wxSize( 305, 165 ) );
    metricBox->Add( m_lblMetrics, 1, wxEXPAND | wxALL, 6 );
    sigSizer->Add( metricBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 4 );

    sigPanel->SetSizer( sigSizer );
    m_sideNotebook->AddPage( sigPanel, _( "Signals" ) );

    // --- Tab 3: Stackup ---
    wxPanel*    stPanel = new wxPanel( m_sideNotebook );
    wxBoxSizer* stSizer = new wxBoxSizer( wxVERTICAL );
    m_listStackup = new wxListCtrl( stPanel, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxLC_REPORT | wxLC_HRULES );
    m_listStackup->AppendColumn( _( "Layer" ), wxLIST_FORMAT_LEFT, 82 );
    m_listStackup->AppendColumn( _( "Material" ), wxLIST_FORMAT_LEFT, 68 );
    m_listStackup->AppendColumn( _( "Thick" ), wxLIST_FORMAT_RIGHT, 56 );
    m_listStackup->AppendColumn( _( "\u03B5r" ), wxLIST_FORMAT_RIGHT, 42 );
    m_listStackup->AppendColumn( _( "tan\u03B4" ), wxLIST_FORMAT_RIGHT, 52 );
    stSizer->Add( m_listStackup, 1, wxEXPAND | wxALL, 4 );
    stPanel->SetSizer( stSizer );
    m_sideNotebook->AddPage( stPanel, _( "Stackup" ) );

    return m_sideNotebook;
}


static mpWindow* CreateStyledPlotWindow( wxWindow* aParent )
{
    mpWindow* win = new mpWindow( aParent, wxID_ANY );
    win->EnableDoubleBuffer( true );
    win->SetMargins( 24, 24, 48, 72 );
    win->SetColourTheme( wxColour( 24, 28, 36 ), wxColour( 220, 226, 236 ), wxColour( 48, 56, 70 ) );
    return win;
}


wxWindow* OPENEMS_SIMULATOR_FRAME::buildPlotNotebook( wxWindow* aParent )
{
    wxPanel*    outerPanel = new wxPanel( aParent );
    wxBoxSizer* outerSizer = new wxBoxSizer( wxVERTICAL );

    m_plotNotebook = new wxAuiNotebook( outerPanel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                        wxAUI_NB_TOP | wxAUI_NB_TAB_SPLIT | wxAUI_NB_TAB_MOVE
                                                | wxAUI_NB_SCROLL_BUTTONS );

    m_plotSParams    = CreateStyledPlotWindow( m_plotNotebook );
    m_plotTimeDomain = CreateStyledPlotWindow( m_plotNotebook );

    // Dual-plot Impedance & Phase tab: top = |Z11|, Re(Z11), Im(Z11) Ohm; bottom = S11/S21 Phase (deg)
    wxPanel*    impPhasePanel = new wxPanel( m_plotNotebook );
    wxBoxSizer* impPhaseSizer = new wxBoxSizer( wxVERTICAL );
    m_plotImpedance           = CreateStyledPlotWindow( impPhasePanel );
    m_plotPhase               = CreateStyledPlotWindow( impPhasePanel );
    m_plotImpedance->SetMargins( 18, 20, 38, 72 );
    m_plotPhase->SetMargins( 18, 20, 38, 72 );
    impPhaseSizer->Add( m_plotImpedance, 1, wxEXPAND );
    impPhaseSizer->Add( m_plotPhase, 1, wxEXPAND );
    impPhasePanel->SetSizer( impPhaseSizer );

    auto bindHover = [this]( mpWindow* aPlot )
    {
        aPlot->Bind( wxEVT_MOTION,
                     [this, aPlot]( wxMouseEvent& aEvt )
                     {
                         updatePlotHoverReadout( aPlot, aEvt.GetPosition() );
                         aEvt.Skip();
                     } );
    };

    bindHover( m_plotSParams );
    bindHover( m_plotImpedance );
    bindHover( m_plotPhase );
    bindHover( m_plotTimeDomain );

    m_plotNotebook->AddPage( m_plotSParams, _( "S-Parameters (dB)" ), true );
    m_plotNotebook->AddPage( impPhasePanel, _( "Impedance & Phase" ), false );
    m_plotNotebook->AddPage( m_plotTimeDomain, _( "Time Domain" ), false );

    // Mesh & E-Field preview tab
    wxPanel*    fieldPanel = new wxPanel( m_plotNotebook );
    wxBoxSizer* fieldSizer = new wxBoxSizer( wxVERTICAL );
    wxBoxSizer* optRow     = new wxBoxSizer( wxHORIZONTAL );

    m_chkShowMesh   = new wxCheckBox( fieldPanel, wxID_ANY, _( "Graded Mesh" ) );
    m_chkShowCopper = new wxCheckBox( fieldPanel, wxID_ANY, _( "PCB Copper" ) );
    m_chkShowField  = new wxCheckBox( fieldPanel, wxID_ANY, _( "|E(x,y)| Heatmap" ) );
    m_chkShowPorts  = new wxCheckBox( fieldPanel, wxID_ANY, _( "Ports" ) );
    m_chkLogScale   = new wxCheckBox( fieldPanel, wxID_ANY, _( "Log dB Scale" ) );

    m_chkShowMesh->SetValue( true );
    m_chkShowCopper->SetValue( true );
    m_chkShowField->SetValue( true );
    m_chkShowPorts->SetValue( true );
    m_chkLogScale->SetValue( true );

    optRow->Add( m_chkShowMesh, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 10 );
    optRow->Add( m_chkShowCopper, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 10 );
    optRow->Add( m_chkShowField, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 10 );
    optRow->Add( m_chkShowPorts, 0, wxRIGHT | wxALIGN_CENTER_VERTICAL, 10 );
    optRow->Add( m_chkLogScale, 0, wxALIGN_CENTER_VERTICAL );
    fieldSizer->Add( optRow, 0, wxEXPAND | wxALL, 6 );

    m_fieldCanvas = new OPENEMS_FIELD_CANVAS( fieldPanel );
    fieldSizer->Add( m_fieldCanvas, 1, wxEXPAND );
    fieldPanel->SetSizer( fieldSizer );

    m_chkShowMesh->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& ) { m_fieldCanvas->SetShowMesh( m_chkShowMesh->GetValue() ); } );
    m_chkShowCopper->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& ) { m_fieldCanvas->SetShowCopper( m_chkShowCopper->GetValue() ); } );
    m_chkShowField->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& ) { m_fieldCanvas->SetShowField( m_chkShowField->GetValue() ); } );
    m_chkShowPorts->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& ) { m_fieldCanvas->SetShowPorts( m_chkShowPorts->GetValue() ); } );
    m_chkLogScale->Bind( wxEVT_CHECKBOX, [this]( wxCommandEvent& ) { m_fieldCanvas->SetLogScale( m_chkLogScale->GetValue() ); } );

    m_plotNotebook->AddPage( fieldPanel, _( "Mesh & E-Field Preview" ), false );

    // CSXCAD XML preview tab
    m_txtXmlPreview = new wxTextCtrl( m_plotNotebook, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                      wxDefaultSize, wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL );
    m_txtXmlPreview->SetFont( wxFont( 9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL ) );
    m_plotNotebook->AddPage( m_txtXmlPreview, _( "CSXCAD XML" ), false );

    outerSizer->Add( m_plotNotebook, 1, wxEXPAND );

    m_lblCursorReadout = new wxStaticText(
            outerPanel, wxID_ANY,
            _( "Cursor: Move pointer over any plot for live interpolated frequency / S-parameter / impedance readout" ) );
    m_lblCursorReadout->SetFont( wxFont( 8, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL ) );
    outerSizer->Add( m_lblCursorReadout, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP | wxBOTTOM, 4 );

    outerPanel->SetSizer( outerSizer );
    return outerPanel;
}


wxWindow* OPENEMS_SIMULATOR_FRAME::buildConsolePane( wxWindow* aParent )
{
    wxPanel*    panel = new wxPanel( aParent );
    wxBoxSizer* sizer = new wxBoxSizer( wxVERTICAL );

    wxBoxSizer* statusRow = new wxBoxSizer( wxHORIZONTAL );
    m_lblBackendBadge     = new wxStaticText( panel, wxID_ANY, _( "Backend: Detecting..." ) );
    wxFont badgeFont      = m_lblBackendBadge->GetFont();
    badgeFont.SetWeight( wxFONTWEIGHT_BOLD );
    m_lblBackendBadge->SetFont( badgeFont );

    m_gaugeProgress     = new wxGauge( panel, wxID_ANY, 100, wxDefaultPosition, wxSize( 180, 16 ) );
    m_lblProgressStatus = new wxStaticText( panel, wxID_ANY, _( "Ready" ) );

    statusRow->Add( m_lblBackendBadge, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, 12 );
    statusRow->Add( m_gaugeProgress, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 10 );
    statusRow->Add( m_lblProgressStatus, 0, wxALIGN_CENTER_VERTICAL );
    sizer->Add( statusRow, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, 6 );

    m_txtConsole = new wxTextCtrl( panel, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                                   wxTE_MULTILINE | wxTE_READONLY | wxHSCROLL );
    m_txtConsole->SetFont( wxFont( 9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL ) );
    sizer->Add( m_txtConsole, 1, wxEXPAND | wxALL, 4 );

    panel->SetSizer( sizer );
    return panel;
}


void OPENEMS_SIMULATOR_FRAME::buildAuiPanes()
{
    m_auimgr.AddPane( m_toolbar,
                      wxAuiPaneInfo().Name( "toolbar" ).ToolbarPane().Top().DockFixed()
                              .Gripper( false ).CloseButton( false ) );

    m_auimgr.AddPane( buildSideNotebook( this ),
                      wxAuiPaneInfo().Name( "side_pane" ).Caption( _( "Setup, Ports & Signals" ) )
                              .Left().BestSize( 376, 560 ).MinSize( 300, 300 ).CloseButton( true ) );

    m_auimgr.AddPane( buildPlotNotebook( this ),
                      wxAuiPaneInfo().Name( "plots_pane" ).CenterPane().PaneBorder( false ) );

    m_auimgr.AddPane( buildConsolePane( this ),
                      wxAuiPaneInfo().Name( "console_pane" ).Caption( _( "openEMS Solver Console" ) )
                              .Bottom().BestSize( 900, 185 ).MinSize( 300, 110 ).CloseButton( true ) );

    m_auimgr.Update();
}


PCB_EDIT_FRAME* OPENEMS_SIMULATOR_FRAME::getPcbEditFrame() const
{
    return dynamic_cast<PCB_EDIT_FRAME*>( Kiway().Player( FRAME_PCB_EDITOR, false ) );
}


BOARD* OPENEMS_SIMULATOR_FRAME::getActiveBoard() const
{
    PCB_EDIT_FRAME* frame = getPcbEditFrame();
    return frame ? frame->GetBoard() : nullptr;
}


GLOBAL_SETTINGS OPENEMS_SIMULATOR_FRAME::getActiveSolverSettings() const
{
    if( !m_setup.useGlobalSolverSettings )
        return m_setup.solver;

    if( PCBNEW_SETTINGS* cfg = GetAppSettings<PCBNEW_SETTINGS>( "pcbnew" ) )
        return cfg->m_OpenEms;

    return m_setup.solver;
}


void OPENEMS_SIMULATOR_FRAME::setActiveSolverSettings( const GLOBAL_SETTINGS& aSettings, bool aUpdateGlobal )
{
    m_setup.solver                  = aSettings;
    m_setup.useGlobalSolverSettings = aUpdateGlobal;

    if( aUpdateGlobal )
    {
        if( PCBNEW_SETTINGS* cfg = GetAppSettings<PCBNEW_SETTINGS>( "pcbnew" ) )
        {
            cfg->m_OpenEms = aSettings;
            Pgm().GetSettingsManager().Save( cfg );
        }
    }
}


void OPENEMS_SIMULATOR_FRAME::loadProjectSetup()
{
    BOARD* board = getActiveBoard();
    if( !board )
        return;

    std::string boardPath = board->GetFileName().ToStdString();
    if( boardPath.empty() || boardPath == m_loadedBoardPath )
        return;

    m_loadedBoardPath  = boardPath;
    std::string emPath = PROJECT_SETUP::SidecarPathForBoard( boardPath );
    PROJECT_SETUP loaded;

    if( loaded.LoadFromFile( emPath ) )
    {
        m_setup = loaded;
        appendConsoleLine( wxString::Format( _( "Loaded EM setup from %s" ), wxString::FromUTF8( emPath ) ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::saveProjectSetup()
{
    BOARD* board = getActiveBoard();
    if( !board )
        return;

    std::string boardPath = board->GetFileName().ToStdString();
    if( boardPath.empty() )
        return;

    std::string emPath = PROJECT_SETUP::SidecarPathForBoard( boardPath );
    m_setup.SaveToFile( emPath );
}


void OPENEMS_SIMULATOR_FRAME::SyncFromBoard( bool aUseSelection )
{
    loadProjectSetup();
    m_capturedSelection.clear();

    if( PCB_EDIT_FRAME* frame = getPcbEditFrame() )
    {
        if( PCB_SELECTION_TOOL* selTool = frame->GetToolManager()->GetTool<PCB_SELECTION_TOOL>() )
        {
            const SELECTION& sel = selTool->GetSelection();
            if( !sel.Empty() )
            {
                m_setup.selectedItemUuids.clear();
                std::vector<std::string> nets;

                for( const EDA_ITEM* item : sel )
                {
                    if( !item )
                        continue;
                    m_capturedSelection.push_back( item );
                    m_setup.selectedItemUuids.push_back( item->m_Uuid.AsString().ToStdString() );

                    if( const BOARD_CONNECTED_ITEM* bci = dynamic_cast<const BOARD_CONNECTED_ITEM*>( item ) )
                    {
                        std::string net = bci->GetNetname().ToStdString();
                        if( !net.empty() && std::find( nets.begin(), nets.end(), net ) == nets.end() )
                            nets.push_back( net );
                    }
                }

                if( !nets.empty() )
                    m_setup.selectedNetNames = nets;
            }
        }
    }

    if( aUseSelection && !m_capturedSelection.empty() )
    {
        m_setup.scope = SIM_SCOPE::SELECTED_ITEMS;
        // Re-detect ports tailored to the newly selected items
        m_setup.ports.clear();
    }

    m_choiceScope->SetSelection( static_cast<int>( m_setup.scope ) );
    refreshModelAndUi();
}


void OPENEMS_SIMULATOR_FRAME::refreshModelAndUi()
{
    BOARD* board = getActiveBoard();
    if( !board )
    {
        m_lblScopeSummary->SetLabel( _( "No active PCB board loaded." ) );
        return;
    }

    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    std::string     err;

    if( ExtractBoardEmModel( board, m_setup, settings, m_capturedSelection, m_model, &err ) )
    {
        // Automatic ports belong to the current extraction. Only materialize
        // them in the project setup when the user edits the port list.
        m_lblScopeSummary->SetLabel( wxString::Format(
                _( "%zu tracks, %zu vias, %zu pads, %zu zones\nMesh: %dx%dx%d (%zu cells)" ),
                m_model.segments.size(), m_model.vias.size(), m_model.pads.size(),
                m_model.polygons.size(), m_model.mesh.Nx(), m_model.mesh.Ny(), m_model.mesh.Nz(),
                m_model.mesh.TotalCells() ) );
        m_lblScopeSummary->Wrap( 305 );

        refreshPortsList();
        refreshItemsList();
        refreshStackupList();
        m_fieldCanvas->SetModel( m_model );
        updateXmlPreview();
    }
    else
    {
        m_lblScopeSummary->SetLabel( wxString::FromUTF8( err ) );
    }

    refreshBackendBadge();
}


void OPENEMS_SIMULATOR_FRAME::refreshPortsList()
{
    m_listPorts->DeleteAllItems();

    for( size_t i = 0; i < m_model.ports.size(); ++i )
    {
        const PORT_CONFIG& p = m_model.ports[i];
        long               r = m_listPorts->InsertItem( static_cast<long>( i ), wxString::FromUTF8( p.name ) );
        m_listPorts->SetItem( r, 1, p.active ? _( "TX" ) : _( "Load" ) );
        m_listPorts->SetItem( r, 2, LSET::Name( p.signalLayer ) );
        m_listPorts->SetItem( r, 3, wxString::Format( "%.2f, %.2f", p.xMm, p.yMm ) );
        m_listPorts->SetItem( r, 4, wxString::Format( "%.0f", p.impedanceOhm ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::refreshItemsList()
{
    m_listItems->DeleteAllItems();

    size_t limit = std::min<size_t>( m_model.itemSummaries.size(), 200 );
    for( size_t i = 0; i < limit; ++i )
    {
        const EXTRACTED_ITEM_SUMMARY& s = m_model.itemSummaries[i];
        long                          r = m_listItems->InsertItem( static_cast<long>( i ), wxString::FromUTF8( s.type ) );
        m_listItems->SetItem( r, 1, wxString::FromUTF8( s.label ) );
        m_listItems->SetItem( r, 2, wxString::FromUTF8( s.layer ) );
        m_listItems->SetItem( r, 3, wxString::FromUTF8( s.netName ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::refreshStackupList()
{
    m_listStackup->DeleteAllItems();

    // Display top-to-bottom (F.Cu at top, matching KiCad Board Setup stackup table)
    for( size_t idx = 0; idx < m_model.stackup.size(); ++idx )
    {
        const STACKUP_LAYER& sl = m_model.stackup[m_model.stackup.size() - 1 - idx];
        long                 r  = m_listStackup->InsertItem( static_cast<long>( idx ), wxString::FromUTF8( sl.name ) );
        m_listStackup->SetItem( r, 1, wxString::FromUTF8( sl.material ) );
        m_listStackup->SetItem( r, 2, wxString::Format( "%.3f", sl.thicknessMm ) );
        m_listStackup->SetItem( r, 3,
                                sl.kind == STACKUP_LAYER::KIND::COPPER ? wxString( "-" )
                                                                       : wxString::Format( "%.2f", sl.epsilonR ) );
        m_listStackup->SetItem( r, 4,
                                sl.kind == STACKUP_LAYER::KIND::COPPER ? wxString( "-" )
                                                                       : wxString::Format( "%.4f", sl.lossTangent ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::refreshBackendBadge()
{
    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    m_choiceQuickBackend->SetSelection(
            std::clamp( settings.backend, 0, static_cast<int>( COMPUTE_BACKEND::COUNT ) - 1 ) );

    COMPUTE_BACKEND be     = settings.GetBackend();
    bool            isDark = GetBackgroundColour().GetLuminance() < 0.5;
    wxColour        okCol  = isDark ? wxColour( 88, 224, 138 ) : wxColour( 24, 128, 64 );
    wxColour        warnCol = isDark ? wxColour( 240, 178, 72 ) : wxColour( 185, 110, 20 );

    if( be == COMPUTE_BACKEND::GPU_OPENCL )
    {
        auto devs = EnumerateGpuDevices();
        if( !devs.empty() )
        {
            int idx = std::clamp( settings.gpuDeviceIndex, 0, static_cast<int>( devs.size() ) - 1 );
            m_lblBackendBadge->SetLabel( wxString::Format(
                    _( "Compute: GPU Accelerated — %s" ), wxString::FromUTF8( devs[idx].FormatDisplayLabel() ) ) );
            m_lblBackendBadge->SetForegroundColour( okCol );
            return;
        }
        m_lblBackendBadge->SetLabel( _( "Compute: GPU (no device detected — CPU fallback)" ) );
        m_lblBackendBadge->SetForegroundColour( warnCol );
    }
    else if( be == COMPUTE_BACKEND::CPU_MULTI )
    {
        m_lblBackendBadge->SetLabel( wxString::Format(
                _( "Compute: CPU (Multi-thread, %d threads)" ), settings.GetEffectiveCpuThreads() ) );
        m_lblBackendBadge->SetForegroundColour( wxNullColour );
    }
    else if( be == COMPUTE_BACKEND::CPU_SINGLE )
    {
        m_lblBackendBadge->SetLabel( _( "Compute: CPU (Single-thread)" ) );
        m_lblBackendBadge->SetForegroundColour( wxNullColour );
    }
    else
    {
        std::string bin = settings.openEmsBinaryPath.ToStdString();
        if( bin.empty() )
            bin = DetectExternalOpenEmsBinary();
        m_lblBackendBadge->SetLabel( wxString::Format(
                _( "Compute: External openEMS CLI (%s)" ),
                bin.empty() ? _( "not installed" ) : wxString::FromUTF8( bin ) ) );
        m_lblBackendBadge->SetForegroundColour( wxNullColour );
    }
}


void OPENEMS_SIMULATOR_FRAME::updateXmlPreview()
{
    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    std::string     xml      = GenerateCsxCadXml( m_model, settings );
    m_txtXmlPreview->ChangeValue( wxString::FromUTF8( xml ) );
}


void OPENEMS_SIMULATOR_FRAME::appendConsoleLine( const wxString& aLine )
{
    if( m_txtConsole )
    {
        m_txtConsole->AppendText( aLine + "\n" );
    }
}


void OPENEMS_SIMULATOR_FRAME::updateRunningStateUi( bool aRunning )
{
    m_toolbar->EnableTool( ID_OPENEMS_RUN, !aRunning );
    m_toolbar->EnableTool( ID_OPENEMS_STOP, aRunning );
    m_choiceQuickBackend->Enable( !aRunning );
    m_choiceScope->Enable( !aRunning );
    m_toolbar->Refresh();
}


void OPENEMS_SIMULATOR_FRAME::StartSimulation()
{
    if( m_running.load() )
        return;

    refreshModelAndUi();

    if( m_model.ports.empty() )
    {
        wxMessageBox( _( "No EM ports are defined. Select copper traces/pads or click Auto Ports first." ),
                      _( "EM Simulator (openEMS)" ), wxOK | wxICON_WARNING, this );
        return;
    }

    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    std::string     valErr;
    if( !settings.Validate( valErr ) )
    {
        wxMessageBox( wxString::FromUTF8( valErr ), _( "Invalid EM Simulator Settings" ),
                      wxOK | wxICON_ERROR, this );
        return;
    }

    if( m_worker.joinable() )
        m_worker.join();

    m_cancelRequested.store( false );
    m_running.store( true );
    updateRunningStateUi( true );

    m_txtConsole->Clear();
    m_gaugeProgress->SetValue( 0 );
    m_lblProgressStatus->SetLabel( _( "Running FDTD..." ) );
    m_fieldCanvas->ClearFieldData();

    BOARD_EM_MODEL modelCopy = m_model;

    m_worker = std::thread(
            [this, modelCopy, settings]()
            {
                auto logCb = [this]( const std::string& aLine )
                {
                    auto* evt = new wxCommandEvent( EVT_OPENEMS_LOG );
                    evt->SetString( wxString::FromUTF8( aLine ) );
                    wxQueueEvent( this, evt );
                };

                auto progCb = [this]( int aStep, int aMaxSteps, double aEnergyDb, double aMSamples )
                {
                    auto* evt = new wxCommandEvent( EVT_OPENEMS_PROGRESS );
                    int   pct = std::clamp( ( aStep * 100 ) / std::max( 1, aMaxSteps ), 0, 100 );
                    evt->SetInt( pct );
                    evt->SetString( wxString::Format(
                            _( "Step %d/%d | Energy %.1f dB | %.1f MSamples/s" ),
                            aStep, aMaxSteps, aEnergyDb, aMSamples ) );
                    wxQueueEvent( this, evt );
                };

                auto res = std::make_shared<SIMULATION_RESULT>(
                        RunFdtdSimulation( modelCopy, settings, &m_cancelRequested, logCb, progCb ) );

                m_pendingResult = res;
                auto* doneEvt   = new wxCommandEvent( EVT_OPENEMS_FINISHED );
                wxQueueEvent( this, doneEvt );
            } );
}


void OPENEMS_SIMULATOR_FRAME::StopSimulation()
{
    if( m_running.load() )
    {
        m_cancelRequested.store( true );
        m_lblProgressStatus->SetLabel( _( "Stopping..." ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::onWorkerLog( wxCommandEvent& aEvent )
{
    appendConsoleLine( aEvent.GetString() );
}


void OPENEMS_SIMULATOR_FRAME::onWorkerProgress( wxCommandEvent& aEvent )
{
    m_gaugeProgress->SetValue( aEvent.GetInt() );
    m_lblProgressStatus->SetLabel( aEvent.GetString() );
    m_lblProgressStatus->GetParent()->Layout();
}


void OPENEMS_SIMULATOR_FRAME::onWorkerFinished( wxCommandEvent& )
{
    if( m_worker.joinable() )
        m_worker.join();

    m_running.store( false );
    updateRunningStateUi( false );

    if( m_pendingResult )
    {
        m_lastResult = *m_pendingResult;
        m_pendingResult.reset();
    }

    if( m_lastResult.success )
    {
        m_gaugeProgress->SetValue( 100 );
        m_lblProgressStatus->SetLabel( wxString::Format(
                _( "Done: %.1f ms | %.1f MSamples/s | %s" ),
                m_lastResult.elapsedMs, m_lastResult.mSamplesPerSec,
                wxString::FromUTF8( m_lastResult.executedDeviceName ) ) );
        m_lblProgressStatus->GetParent()->Layout();

        if( !m_lastResult.fieldSliceXY.empty() )
            m_fieldCanvas->SetFieldData( m_lastResult.nx, m_lastResult.ny,
                                         m_lastResult.fieldSliceXY, m_lastResult.fieldSliceZMm );

        if( !m_lastResult.csxCadXml.empty() )
            m_txtXmlPreview->ChangeValue( wxString::FromUTF8( m_lastResult.csxCadXml ) );

        updatePlots();
        saveProjectSetup();

        // Update RF Metrics summary card
        if( !m_lastResult.s11Db.empty() )
        {
            double minS11 = *std::min_element( m_lastResult.s11Db.begin(), m_lastResult.s11Db.end() );
            size_t mid    = m_lastResult.freqsGHz.size() / 2;
            wxString port2Info;
            if( m_lastResult.numPorts >= 2 && mid < m_lastResult.s21Db.size() )
            {
                port2Info = wxString::Format(
                        _( "S21 @ %.2f GHz: %.2f dB  |  S12: %.2f dB\n"
                           "Reciprocity: max |S12-S21| = %.4f\n" ),
                        m_lastResult.freqsGHz[mid], m_lastResult.s21Db[mid],
                        mid < m_lastResult.s12Db.size() ? m_lastResult.s12Db[mid] : m_lastResult.s21Db[mid],
                        m_lastResult.reciprocityMaxErr );
            }

            wxString metrics = wxString::Format(
                    _( "Device: %s\n"
                       "Backend: %s%s\n"
                       "Mesh: %d x %d x %d (%zu cells)\n"
                       "Steps: %d (%.1f ms, %.1f MSamples/s)\n"
                       "S11 min: %.2f dB | @ %.2f GHz: %.2f dB\n"
                       "%s"
                       "|Z11| @ %.2f GHz: %.1f \u03A9" ),
                    wxString::FromUTF8( m_lastResult.executedDeviceName ),
                    wxString::FromUTF8( BackendToString( m_lastResult.executedBackend ) ),
                    m_lastResult.usedFallback ? _( " (fallback)" ) : wxString(),
                    m_lastResult.nx, m_lastResult.ny, m_lastResult.nz, m_lastResult.totalCells,
                    m_lastResult.stepsExecuted, m_lastResult.elapsedMs, m_lastResult.mSamplesPerSec,
                    minS11, m_lastResult.freqsGHz[mid], m_lastResult.s11Db[mid],
                    port2Info,
                    m_lastResult.freqsGHz[mid], m_lastResult.z11MagOhm[mid] );
            m_lblMetrics->SetLabel( metrics );
            m_lblMetrics->Wrap( 335 );
            m_sideNotebook->Layout();
        }
    }
    else
    {
        m_gaugeProgress->SetValue( 0 );
        m_lblProgressStatus->SetLabel( wxString::FromUTF8(
                m_lastResult.errorMessage.empty() ? "Stopped" : m_lastResult.errorMessage ) );
    }
}


template <typename BaseScale>
class OPENEMS_LIN_SCALE : public BaseScale
{
public:
    OPENEMS_LIN_SCALE( const wxString& aName, const wxString& aUnit, int aFlags ) :
            BaseScale( aName, aFlags, false ),
            m_unit( aUnit )
    {}

protected:
    void formatLabels() override
    {
        for( auto& lbl : this->m_tickLabels )
        {
            double v = ( std::abs( lbl.pos ) < 1e-9 ) ? 0.0 : lbl.pos;
            lbl.label = wxString::Format( "%.3g%s", v, m_unit );
        }
    }

private:
    wxString m_unit;
};


static void AddCurveToPlot( mpWindow* aPlot, mpScaleBase* aScaleX, mpScaleBase* aScaleY,
                            const wxString& aName, const std::vector<double>& aX,
                            const std::vector<double>& aY, const wxColour& aColour, int aWidth = 2 )
{
    if( aX.empty() || aX.size() != aY.size() )
        return;

    auto* vec = new mpFXYVector( aName );
    vec->SetData( aX, aY );
    vec->SetContinuity( true );
    vec->SetPen( wxPen( aColour, aWidth ) );
    vec->ShowName( false );
    vec->SetScale( aScaleX, aScaleY );
    aPlot->AddLayer( vec, false );
}


void OPENEMS_SIMULATOR_FRAME::populateSParamPlot()
{
    m_sParamScaleX = nullptr;
    m_plotSParams->DelAllLayers( true, false );

    auto* xAxis = new OPENEMS_LIN_SCALE<mpScaleX>( _( "Frequency (GHz)" ), wxT( " GHz" ), mpALIGN_BOTTOM );
    auto* yAxis = new OPENEMS_LIN_SCALE<mpScaleY>( _( "Magnitude (dB)" ), wxT( " dB" ), mpALIGN_LEFT );
    xAxis->SetNameAlign( mpALIGN_BOTTOM );
    yAxis->SetNameAlign( mpALIGN_LEFT );
    xAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );
    yAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );

    m_plotSParams->AddLayer( xAxis, false );
    m_plotSParams->AddLayer( yAxis, false );
    m_sParamScaleX = xAxis;

    if( m_lastResult.success && !m_lastResult.freqsGHz.empty() )
    {
        if( m_checkSignals->IsChecked( 0 ) )
            AddCurveToPlot( m_plotSParams, xAxis, yAxis, _( "S11 (dB)" ), m_lastResult.freqsGHz,
                            m_lastResult.s11Db, wxColour( 255, 107, 107 ), 2 );

        if( m_lastResult.numPorts >= 2 && m_checkSignals->IsChecked( 1 ) )
            AddCurveToPlot( m_plotSParams, xAxis, yAxis, _( "S21 (dB)" ), m_lastResult.freqsGHz,
                            m_lastResult.s21Db, wxColour( 64, 224, 155 ), 2 );

        if( m_lastResult.numPorts >= 2 && m_checkSignals->IsChecked( 2 ) )
            AddCurveToPlot( m_plotSParams, xAxis, yAxis, _( "S12 (dB)" ), m_lastResult.freqsGHz,
                            m_lastResult.s12Db, wxColour( 255, 196, 77 ), 2 );

        if( m_lastResult.numPorts >= 2 && m_checkSignals->IsChecked( 3 ) )
            AddCurveToPlot( m_plotSParams, xAxis, yAxis, _( "S22 (dB)" ), m_lastResult.freqsGHz,
                            m_lastResult.s22Db, wxColour( 138, 180, 255 ), 2 );

        // Position legend in the mid-left open area away from the 0 dB S21 passband trace
        auto* legend = new mpInfoLegend( wxRect( 96, 124, 120, 66 ), wxTRANSPARENT_BRUSH );
        legend->SetVisible( true );
        m_plotSParams->AddLayer( legend, false );

        m_plotSParams->Fit();
    }

    m_plotSParams->UpdateAll();
}


void OPENEMS_SIMULATOR_FRAME::populateImpedancePlot()
{
    m_impScaleX = nullptr;
    m_plotImpedance->DelAllLayers( true, false );

    auto* xAxis = new OPENEMS_LIN_SCALE<mpScaleX>( _( "Frequency (GHz)" ), wxT( " GHz" ), mpALIGN_BOTTOM );
    auto* yAxis = new OPENEMS_LIN_SCALE<mpScaleY>( _( "Input Impedance (\u03A9)" ), wxT( " \u03A9" ), mpALIGN_LEFT );
    xAxis->SetNameAlign( mpALIGN_BOTTOM );
    yAxis->SetNameAlign( mpALIGN_LEFT );
    xAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );
    yAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );

    m_plotImpedance->AddLayer( xAxis, false );
    m_plotImpedance->AddLayer( yAxis, false );
    m_impScaleX = xAxis;

    if( m_lastResult.success && !m_lastResult.freqsGHz.empty() && m_checkSignals->IsChecked( 4 ) )
    {
        AddCurveToPlot( m_plotImpedance, xAxis, yAxis, _( "|Z11| (\u03A9)" ), m_lastResult.freqsGHz,
                        m_lastResult.z11MagOhm, wxColour( 96, 196, 255 ), 2 );

        if( m_lastResult.z11RealOhm.size() == m_lastResult.freqsGHz.size() )
            AddCurveToPlot( m_plotImpedance, xAxis, yAxis, _( "Re(Z11) (\u03A9)" ), m_lastResult.freqsGHz,
                            m_lastResult.z11RealOhm, wxColour( 104, 228, 160 ), 2 );

        if( m_lastResult.z11ImagOhm.size() == m_lastResult.freqsGHz.size() )
            AddCurveToPlot( m_plotImpedance, xAxis, yAxis, _( "Im(Z11) (\u03A9)" ), m_lastResult.freqsGHz,
                            m_lastResult.z11ImagOhm, wxColour( 255, 192, 92 ), 2 );

        // 50-ohm reference line
        std::vector<double> refX = { m_lastResult.freqsGHz.front(), m_lastResult.freqsGHz.back() };
        std::vector<double> refY = { m_lastResult.z0Ohm, m_lastResult.z0Ohm };
        AddCurveToPlot( m_plotImpedance, xAxis, yAxis, _( "Z0 = 50 \u03A9" ), refX, refY,
                        wxColour( 180, 180, 195 ), 1 );

        auto* legend = new mpInfoLegend( wxRect( 96, 18, 130, 74 ), wxTRANSPARENT_BRUSH );
        legend->SetVisible( true );
        m_plotImpedance->AddLayer( legend, false );
        m_plotImpedance->Fit();
    }

    m_plotImpedance->UpdateAll();
}


void OPENEMS_SIMULATOR_FRAME::populatePhasePlot()
{
    if( !m_plotPhase )
        return;

    m_phaseScaleX = nullptr;
    m_plotPhase->DelAllLayers( true, false );

    auto* xAxis = new OPENEMS_LIN_SCALE<mpScaleX>( _( "Frequency (GHz)" ), wxT( " GHz" ), mpALIGN_BOTTOM );
    auto* yAxis = new OPENEMS_LIN_SCALE<mpScaleY>( _( "Phase (deg)" ), wxT( "\u00B0" ), mpALIGN_LEFT );
    xAxis->SetNameAlign( mpALIGN_BOTTOM );
    yAxis->SetNameAlign( mpALIGN_LEFT );
    xAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );
    yAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );

    m_plotPhase->AddLayer( xAxis, false );
    m_plotPhase->AddLayer( yAxis, false );
    m_phaseScaleX = xAxis;

    if( m_lastResult.success && !m_lastResult.freqsGHz.empty() && m_checkSignals->IsChecked( 7 ) )
    {
        if( m_lastResult.s11Deg.size() == m_lastResult.freqsGHz.size() )
            AddCurveToPlot( m_plotPhase, xAxis, yAxis, _( "\u2220S11 (deg)" ), m_lastResult.freqsGHz,
                            m_lastResult.s11Deg, wxColour( 255, 107, 107 ), 2 );

        if( m_lastResult.numPorts >= 2 && m_lastResult.s21Deg.size() == m_lastResult.freqsGHz.size() )
            AddCurveToPlot( m_plotPhase, xAxis, yAxis, _( "\u2220S21 (deg)" ), m_lastResult.freqsGHz,
                            m_lastResult.s21Deg, wxColour( 64, 224, 155 ), 2 );

        auto* legend = new mpInfoLegend( wxRect( 96, 18, 128, 46 ), wxTRANSPARENT_BRUSH );
        legend->SetVisible( true );
        m_plotPhase->AddLayer( legend, false );
        m_plotPhase->Fit();
    }

    m_plotPhase->UpdateAll();
}


void OPENEMS_SIMULATOR_FRAME::populateTimeDomainPlot()
{
    m_timeScaleX = nullptr;
    m_plotTimeDomain->DelAllLayers( true, false );

    auto* xAxis = new OPENEMS_LIN_SCALE<mpScaleX>( _( "Time (ns)" ), wxT( " ns" ), mpALIGN_BOTTOM );
    auto* yAxis = new OPENEMS_LIN_SCALE<mpScaleY>( _( "Port Voltage (V)" ), wxT( " V" ), mpALIGN_LEFT );
    xAxis->SetNameAlign( mpALIGN_BOTTOM );
    yAxis->SetNameAlign( mpALIGN_LEFT );
    xAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );
    yAxis->SetPen( wxPen( wxColour( 120, 132, 150 ), 1 ) );

    m_plotTimeDomain->AddLayer( xAxis, false );
    m_plotTimeDomain->AddLayer( yAxis, false );
    m_timeScaleX = xAxis;

    if( m_lastResult.success && !m_lastResult.timeNs.empty() )
    {
        if( m_lastResult.numPorts >= 1 && m_checkSignals->IsChecked( 5 ) )
            AddCurveToPlot( m_plotTimeDomain, xAxis, yAxis, _( "V1(t) Port 1" ), m_lastResult.timeNs,
                            m_lastResult.portVoltageV[0], wxColour( 255, 132, 92 ), 2 );

        if( m_lastResult.numPorts >= 2 && m_checkSignals->IsChecked( 6 ) )
            AddCurveToPlot( m_plotTimeDomain, xAxis, yAxis, _( "V2(t) Port 2" ), m_lastResult.timeNs,
                            m_lastResult.portVoltageV[1], wxColour( 64, 224, 155 ), 2 );

        auto* legend = new mpInfoLegend( wxRect( 96, 22, 130, 46 ), wxTRANSPARENT_BRUSH );
        legend->SetVisible( true );
        m_plotTimeDomain->AddLayer( legend, false );
        m_plotTimeDomain->Fit();
    }

    m_plotTimeDomain->UpdateAll();
}


void OPENEMS_SIMULATOR_FRAME::updatePlots()
{
    populateSParamPlot();
    populateImpedancePlot();
    populatePhasePlot();
    populateTimeDomainPlot();

    if( m_lblCursorReadout && m_lastResult.success && !m_lastResult.freqsGHz.empty() )
    {
        size_t mid = m_lastResult.freqsGHz.size() / 2;
        if( m_lastResult.numPorts >= 2 && mid < m_lastResult.s21Db.size() )
        {
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ %.2f GHz:  S11 = %.2f dB  |  S21 = %.2f dB  |  S12 = %.2f dB  |  S22 = %.2f dB  |  |Z11| = %.1f \u03A9  |  \u2220S21 = %.1f\u00B0" ),
                    m_lastResult.freqsGHz[mid], m_lastResult.s11Db[mid], m_lastResult.s21Db[mid],
                    mid < m_lastResult.s12Db.size() ? m_lastResult.s12Db[mid] : m_lastResult.s21Db[mid],
                    mid < m_lastResult.s22Db.size() ? m_lastResult.s22Db[mid] : m_lastResult.s11Db[mid],
                    mid < m_lastResult.z11MagOhm.size() ? m_lastResult.z11MagOhm[mid] : m_lastResult.z0Ohm,
                    mid < m_lastResult.s21Deg.size() ? m_lastResult.s21Deg[mid] : 0.0 ) );
        }
        else
        {
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ %.2f GHz:  S11 = %.2f dB  |  |Z11| = %.1f \u03A9  |  \u2220S11 = %.1f\u00B0" ),
                    m_lastResult.freqsGHz[mid], m_lastResult.s11Db[mid],
                    mid < m_lastResult.z11MagOhm.size() ? m_lastResult.z11MagOhm[mid] : m_lastResult.z0Ohm,
                    mid < m_lastResult.s11Deg.size() ? m_lastResult.s11Deg[mid] : 0.0 ) );
        }
    }
}


void OPENEMS_SIMULATOR_FRAME::updatePlotHoverReadout( mpWindow* aPlot, const wxPoint& aPos )
{
    if( !m_lblCursorReadout || !m_lastResult.success || !aPlot )
        return;

    auto sampleLinear = []( const std::vector<double>& aX, const std::vector<double>& aY,
                            double aTargetX, double& aOutY ) -> bool
    {
        if( aX.empty() || aX.size() != aY.size() )
            return false;
        if( aTargetX <= aX.front() )
        {
            aOutY = aY.front();
            return true;
        }
        if( aTargetX >= aX.back() )
        {
            aOutY = aY.back();
            return true;
        }
        auto it = std::lower_bound( aX.begin(), aX.end(), aTargetX );
        size_t i1 = static_cast<size_t>( it - aX.begin() );
        size_t i0 = ( i1 > 0 ) ? i1 - 1 : 0;
        double dx = aX[i1] - aX[i0];
        double t  = ( dx > 1e-12 ) ? ( aTargetX - aX[i0] ) / dx : 0.0;
        aOutY     = aY[i0] + t * ( aY[i1] - aY[i0] );
        return true;
    };

    if( aPlot == m_plotTimeDomain )
    {
        if( !m_timeScaleX || m_lastResult.timeNs.empty() )
            return;

        double tNs = m_timeScaleX->TransformFromPlot( aPlot->p2x( aPos.x ) );
        tNs        = std::clamp( tNs, m_lastResult.timeNs.front(), m_lastResult.timeNs.back() );

        double v1 = 0.0, v2 = 0.0;
        bool   hasV1 = ( m_lastResult.numPorts >= 1 )
                       && sampleLinear( m_lastResult.timeNs, m_lastResult.portVoltageV[0], tNs, v1 );
        bool   hasV2 = ( m_lastResult.numPorts >= 2 )
                       && sampleLinear( m_lastResult.timeNs, m_lastResult.portVoltageV[1], tNs, v2 );

        if( hasV1 && hasV2 )
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ t = %.3f ns:  V1(t) = %.4f V  |  V2(t) = %.4f V" ), tNs, v1, v2 ) );
        else if( hasV1 )
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ t = %.3f ns:  V1(t) = %.4f V" ), tNs, v1 ) );
        return;
    }

    mpScaleBase* scaleX = nullptr;
    if( aPlot == m_plotSParams )
        scaleX = m_sParamScaleX;
    else if( aPlot == m_plotImpedance )
        scaleX = m_impScaleX;
    else if( aPlot == m_plotPhase )
        scaleX = m_phaseScaleX;

    if( !scaleX || m_lastResult.freqsGHz.empty() )
        return;

    double fGHz = scaleX->TransformFromPlot( aPlot->p2x( aPos.x ) );
    fGHz        = std::clamp( fGHz, m_lastResult.freqsGHz.front(), m_lastResult.freqsGHz.back() );

    double s11 = 0.0, s21 = 0.0, s12 = 0.0, s22 = 0.0;
    double zMag = 0.0, zRe = 0.0, zIm = 0.0, ph11 = 0.0, ph21 = 0.0;
    sampleLinear( m_lastResult.freqsGHz, m_lastResult.s11Db, fGHz, s11 );
    sampleLinear( m_lastResult.freqsGHz, m_lastResult.z11MagOhm, fGHz, zMag );
    sampleLinear( m_lastResult.freqsGHz, m_lastResult.z11RealOhm, fGHz, zRe );
    sampleLinear( m_lastResult.freqsGHz, m_lastResult.z11ImagOhm, fGHz, zIm );
    sampleLinear( m_lastResult.freqsGHz, m_lastResult.s11Deg, fGHz, ph11 );

    if( m_lastResult.numPorts >= 2 )
    {
        sampleLinear( m_lastResult.freqsGHz, m_lastResult.s21Db, fGHz, s21 );
        sampleLinear( m_lastResult.freqsGHz, m_lastResult.s12Db, fGHz, s12 );
        sampleLinear( m_lastResult.freqsGHz, m_lastResult.s22Db, fGHz, s22 );
        sampleLinear( m_lastResult.freqsGHz, m_lastResult.s21Deg, fGHz, ph21 );

        if( aPlot == m_plotImpedance || aPlot == m_plotPhase )
        {
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ %.2f GHz:  |Z11| = %.1f \u03A9 (Re %.1f, Im %+.1f \u03A9)  |  \u2220S11 = %.1f\u00B0  |  \u2220S21 = %.1f\u00B0" ),
                    fGHz, zMag, zRe, zIm, ph11, ph21 ) );
        }
        else
        {
            m_lblCursorReadout->SetLabel( wxString::Format(
                    _( "Cursor @ %.2f GHz:  S11 = %.2f dB  |  S21 = %.2f dB  |  S12 = %.2f dB  |  S22 = %.2f dB  |  |Z11| = %.1f \u03A9  |  \u2220S21 = %.1f\u00B0" ),
                    fGHz, s11, s21, s12, s22, zMag, ph21 ) );
        }
    }
    else
    {
        m_lblCursorReadout->SetLabel( wxString::Format(
                _( "Cursor @ %.2f GHz:  S11 = %.2f dB  |  |Z11| = %.1f \u03A9 (Re %.1f, Im %+.1f \u03A9)  |  \u2220S11 = %.1f\u00B0" ),
                fGHz, s11, zMag, zRe, zIm, ph11 ) );
    }
}


void OPENEMS_SIMULATOR_FRAME::onAuiPaneClose( wxAuiManagerEvent& aEvent )
{
    if( wxAuiPaneInfo* pane = aEvent.GetPane() )
    {
        if( wxMenuBar* mb = GetMenuBar() )
        {
            if( pane->name == "side_pane" )
                mb->Check( ID_OPENEMS_TOGGLE_SIDE, false );
            else if( pane->name == "console_pane" )
                mb->Check( ID_OPENEMS_TOGGLE_CONSOLE, false );
        }
    }

    aEvent.Skip();
}


void OPENEMS_SIMULATOR_FRAME::ShowSettingsDialog()
{
    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    DIALOG_OPENEMS_SETTINGS dlg( this, settings );

    if( dlg.ShowModal() == wxID_OK )
    {
        setActiveSolverSettings( settings, dlg.ApplyToGlobalPreferences() );
        saveProjectSetup();
        refreshModelAndUi();
    }
}


void OPENEMS_SIMULATOR_FRAME::onRun( wxCommandEvent& )       { StartSimulation(); }
void OPENEMS_SIMULATOR_FRAME::onStop( wxCommandEvent& )      { StopSimulation(); }
void OPENEMS_SIMULATOR_FRAME::onSettings( wxCommandEvent& )  { ShowSettingsDialog(); }
void OPENEMS_SIMULATOR_FRAME::onSyncSelection( wxCommandEvent& ) { SyncFromBoard( true ); }


void OPENEMS_SIMULATOR_FRAME::onAutoPorts( wxCommandEvent& )
{
    m_setup.ports.clear();
    refreshModelAndUi();
    saveProjectSetup();
}


void OPENEMS_SIMULATOR_FRAME::onAddPort( wxCommandEvent& )
{
    PORT_CONFIG p;
    p.id           = static_cast<int>( m_model.ports.size() ) + 1;
    p.name         = "Port " + std::to_string( p.id );
    p.xMm          = 0.5 * ( m_model.xMinMm + m_model.xMaxMm );
    p.yMm          = 0.5 * ( m_model.yMinMm + m_model.yMaxMm );
    p.active       = m_model.ports.empty();
    p.impedanceOhm = 50.0;

    DIALOG_OPENEMS_PORT dlg( this, p, m_model );
    if( dlg.ShowModal() == wxID_OK )
    {
        m_setup.ports = m_model.ports;
        m_setup.ports.push_back( p );
        refreshModelAndUi();
        saveProjectSetup();
    }
}


void OPENEMS_SIMULATOR_FRAME::onEditPort( wxCommandEvent& )
{
    long sel = m_listPorts->GetNextItem( -1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED );
    if( sel < 0 || sel >= static_cast<long>( m_model.ports.size() ) )
        return;

    PORT_CONFIG p = m_model.ports[sel];
    DIALOG_OPENEMS_PORT dlg( this, p, m_model );
    if( dlg.ShowModal() == wxID_OK )
    {
        m_setup.ports = m_model.ports;
        m_setup.ports[sel] = p;
        refreshModelAndUi();
        saveProjectSetup();
    }
}


void OPENEMS_SIMULATOR_FRAME::onRemovePort( wxCommandEvent& )
{
    long sel = m_listPorts->GetNextItem( -1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED );
    if( sel < 0 || sel >= static_cast<long>( m_model.ports.size() ) )
        return;

    m_setup.ports = m_model.ports;
    m_setup.ports.erase( m_setup.ports.begin() + sel );
    for( size_t i = 0; i < m_setup.ports.size(); ++i )
        m_setup.ports[i].id = static_cast<int>( i + 1 );

    refreshModelAndUi();
    saveProjectSetup();
}


void OPENEMS_SIMULATOR_FRAME::onExportXml( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Export openEMS CSXCAD XML" ), wxEmptyString, "simulation.xml",
                      _( "openEMS CSXCAD XML (*.xml)|*.xml" ), wxFD_SAVE | wxFD_OVERWRITE_PROMPT );
    if( dlg.ShowModal() != wxID_OK )
        return;

    std::string err;
    if( WriteCsxCadXmlFile( dlg.GetPath().ToStdString(), m_model, getActiveSolverSettings(), &err ) )
    {
        m_setup.lastCsxXmlPath = dlg.GetPath().ToStdString();
        saveProjectSetup();
        appendConsoleLine( wxString::Format( _( "Exported CSXCAD XML: %s" ), dlg.GetPath() ) );
    }
    else
    {
        wxMessageBox( wxString::FromUTF8( err ), _( "Export Error" ), wxOK | wxICON_ERROR, this );
    }
}


void OPENEMS_SIMULATOR_FRAME::onExportTouchstone( wxCommandEvent& )
{
    if( !m_lastResult.success || m_lastResult.sMatrix.empty() )
    {
        wxMessageBox( _( "Run a simulation first to generate S-parameter results." ),
                      _( "Export Touchstone" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    wxString ext = wxString::Format( "s%dp", std::max( 1, m_lastResult.numPorts ) );
    wxFileDialog dlg( this, _( "Export Touchstone S-Parameters" ), wxEmptyString,
                      "simulation." + ext,
                      wxString::Format( _( "Touchstone Files (*.%s)|*.%s|All Files (*.*)|*.*" ), ext, ext ),
                      wxFD_SAVE | wxFD_OVERWRITE_PROMPT );
    if( dlg.ShowModal() != wxID_OK )
        return;

    std::string err;
    if( WriteTouchstoneFile( dlg.GetPath().ToStdString(), m_lastResult.freqsGHz, m_lastResult.sMatrix,
                             m_lastResult.numPorts, m_lastResult.z0Ohm, true, &err ) )
    {
        m_setup.lastTouchstonePath = dlg.GetPath().ToStdString();
        saveProjectSetup();
        appendConsoleLine( wxString::Format( _( "Exported Touchstone S-parameters: %s" ), dlg.GetPath() ) );
    }
    else
    {
        wxMessageBox( wxString::FromUTF8( err ), _( "Export Error" ), wxOK | wxICON_ERROR, this );
    }
}


void OPENEMS_SIMULATOR_FRAME::onSaveSetup( wxCommandEvent& )
{
    saveProjectSetup();
    appendConsoleLine( _( "Saved EM simulation setup (.kicad_ems)." ) );
}


void OPENEMS_SIMULATOR_FRAME::onLoadSetup( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Open EM Simulation Setup" ), wxEmptyString, wxEmptyString,
                      _( "KiCad EM Setup (*.kicad_ems)|*.kicad_ems" ), wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() != wxID_OK )
        return;

    std::string err;
    if( m_setup.LoadFromFile( dlg.GetPath().ToStdString(), &err ) )
    {
        m_choiceScope->SetSelection( static_cast<int>( m_setup.scope ) );
        refreshModelAndUi();
    }
    else
    {
        wxMessageBox( wxString::FromUTF8( err ), _( "Load Error" ), wxOK | wxICON_ERROR, this );
    }
}


void OPENEMS_SIMULATOR_FRAME::onZoomFit( wxCommandEvent& )
{
    if( m_plotSParams )
        m_plotSParams->Fit();
    if( m_plotImpedance )
        m_plotImpedance->Fit();
    if( m_plotPhase )
        m_plotPhase->Fit();
    if( m_plotTimeDomain )
        m_plotTimeDomain->Fit();
}


void OPENEMS_SIMULATOR_FRAME::onScopeChanged( wxCommandEvent& )
{
    int sel = m_choiceScope->GetSelection();
    if( sel >= 0 && sel < static_cast<int>( SIM_SCOPE::COUNT ) )
        m_setup.scope = static_cast<SIM_SCOPE>( sel );

    refreshModelAndUi();
    saveProjectSetup();
}


void OPENEMS_SIMULATOR_FRAME::onQuickBackendChanged( wxCommandEvent& )
{
    GLOBAL_SETTINGS settings = getActiveSolverSettings();
    settings.backend         = std::max( 0, m_choiceQuickBackend->GetSelection() );
    setActiveSolverSettings( settings, false );
    saveProjectSetup();
    refreshBackendBadge();
}


void OPENEMS_SIMULATOR_FRAME::onSignalToggle( wxCommandEvent& )
{
    updatePlots();
}


void OPENEMS_SIMULATOR_FRAME::onToggleSidePane( wxCommandEvent& aEvent )
{
    m_auimgr.GetPane( "side_pane" ).Show( aEvent.IsChecked() );
    m_auimgr.Update();
}


void OPENEMS_SIMULATOR_FRAME::onToggleConsolePane( wxCommandEvent& aEvent )
{
    m_auimgr.GetPane( "console_pane" ).Show( aEvent.IsChecked() );
    m_auimgr.Update();
}


void OPENEMS_SIMULATOR_FRAME::onCloseWindow( wxCloseEvent& aEvent )
{
    StopSimulation();

    if( m_worker.joinable() )
        m_worker.join();

    saveProjectSetup();
    aEvent.Skip();
}

} // namespace OPENEMS
