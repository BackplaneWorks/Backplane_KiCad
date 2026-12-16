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

#include "panel_openems_settings.h"

#include <pcbnew_settings.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/filedlg.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <thread>

namespace OPENEMS
{

PANEL_PCBNEW_OPENEMS_PREFERENCES::PANEL_PCBNEW_OPENEMS_PREFERENCES( wxWindow* aParent,
                                                                    GLOBAL_SETTINGS* aExternalTarget ) :
        RESETTABLE_PANEL( aParent ),
        m_externalTarget( aExternalTarget )
{
    buildUi();
    refreshGpuDevices();
    updateControlStates();
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::buildUi()
{
    wxBoxSizer* rootSizer = new wxBoxSizer( wxVERTICAL );

    // --- Section 1: Compute Acceleration ---
    wxStaticBoxSizer* accelBox = new wxStaticBoxSizer( wxVERTICAL, this, _( "Compute Acceleration (CPU / GPU)" ) );
    wxFlexGridSizer*  accelGrid = new wxFlexGridSizer( 3, 6, 10 );
    accelGrid->AddGrowableCol( 1, 1 );

    accelGrid->Add( new wxStaticText( accelBox->GetStaticBox(), wxID_ANY, _( "Compute backend:" ) ),
                    0, wxALIGN_CENTER_VERTICAL );
    m_choiceBackend = new wxChoice( accelBox->GetStaticBox(), wxID_ANY );
    m_choiceBackend->Append( _( "CPU (Single-thread)" ) );
    m_choiceBackend->Append( _( "CPU (Multi-thread)" ) );
    m_choiceBackend->Append( _( "GPU Accelerated (OpenCL)" ) );
    m_choiceBackend->Append( _( "External openEMS CLI" ) );
    accelGrid->Add( m_choiceBackend, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL );
    accelGrid->AddSpacer( 1 );

    int hwThreads = std::max( 1, static_cast<int>( std::thread::hardware_concurrency() ) );
    accelGrid->Add( new wxStaticText( accelBox->GetStaticBox(), wxID_ANY, _( "CPU threads (0 = Auto):" ) ),
                    0, wxALIGN_CENTER_VERTICAL );
    m_spinCpuThreads = new wxSpinCtrl( accelBox->GetStaticBox(), wxID_ANY, "0",
                                       wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0, 128, 0 );
    accelGrid->Add( m_spinCpuThreads, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL );
    m_lblCpuHint = new wxStaticText( accelBox->GetStaticBox(), wxID_ANY,
                                     wxString::Format( _( "(%d logical cores detected)" ), hwThreads ) );
    accelGrid->Add( m_lblCpuHint, 0, wxALIGN_CENTER_VERTICAL );

    accelGrid->Add( new wxStaticText( accelBox->GetStaticBox(), wxID_ANY, _( "GPU compute device:" ) ),
                    0, wxALIGN_CENTER_VERTICAL );
    m_choiceGpuDevice = new wxChoice( accelBox->GetStaticBox(), wxID_ANY );
    accelGrid->Add( m_choiceGpuDevice, 1, wxEXPAND | wxALIGN_CENTER_VERTICAL );
    m_btnRefreshGpu = new wxButton( accelBox->GetStaticBox(), wxID_ANY, _( "Refresh" ) );
    accelGrid->Add( m_btnRefreshGpu, 0, wxALIGN_CENTER_VERTICAL );

    accelBox->Add( accelGrid, 0, wxEXPAND | wxALL, 6 );

    m_lblGpuStatus = new wxStaticText( accelBox->GetStaticBox(), wxID_ANY, wxEmptyString );
    accelBox->Add( m_lblGpuStatus, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    m_chkGpuAutoFallback = new wxCheckBox(
            accelBox->GetStaticBox(), wxID_ANY,
            _( "Automatically fall back to CPU (Multi-thread) if selected GPU or external CLI is unavailable" ) );
    accelBox->Add( m_chkGpuAutoFallback, 0, wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    rootSizer->Add( accelBox, 0, wxEXPAND | wxALL, 6 );

    // --- Section 2: openEMS Runtime & Solver Parameters ---
    wxStaticBoxSizer* solverBox = new wxStaticBoxSizer( wxVERTICAL, this, _( "openEMS Runtime && FDTD Solver" ) );

    wxBoxSizer* binRow = new wxBoxSizer( wxHORIZONTAL );
    binRow->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "openEMS binary path:" ) ),
                 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 8 );
    m_txtOpenEmsBin = new wxTextCtrl( solverBox->GetStaticBox(), wxID_ANY );
    binRow->Add( m_txtOpenEmsBin, 1, wxEXPAND | wxRIGHT, 6 );
    m_btnBrowseBin = new wxButton( solverBox->GetStaticBox(), wxID_ANY, _( "Browse..." ) );
    binRow->Add( m_btnBrowseBin, 0, wxRIGHT, 4 );
    m_btnDetectBin = new wxButton( solverBox->GetStaticBox(), wxID_ANY, _( "Auto-Detect" ) );
    binRow->Add( m_btnDetectBin, 0 );
    solverBox->Add( binRow, 0, wxEXPAND | wxALL, 6 );

    m_lblBinStatus = new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, wxEmptyString );
    solverBox->Add( m_lblBinStatus, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    wxFlexGridSizer* grid = new wxFlexGridSizer( 4, 6, 10 );
    grid->AddGrowableCol( 1, 1 );
    grid->AddGrowableCol( 3, 1 );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Start frequency (GHz):" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinFStart = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "0.10",
                                         wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.0, 200.0, 0.1, 0.1 );
    m_spinFStart->SetDigits( 2 );
    grid->Add( m_spinFStart, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Stop frequency (GHz):" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinFStop = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "10.00",
                                        wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.1, 300.0, 10.0, 0.5 );
    m_spinFStop->SetDigits( 2 );
    grid->Add( m_spinFStop, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Frequency points:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinFreqPoints = new wxSpinCtrl( solverBox->GetStaticBox(), wxID_ANY, "201",
                                       wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 11, 2001, 201 );
    grid->Add( m_spinFreqPoints, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Excitation waveform:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_choiceExcitation = new wxChoice( solverBox->GetStaticBox(), wxID_ANY );
    m_choiceExcitation->Append( _( "Gaussian Pulse" ) );
    m_choiceExcitation->Append( _( "Sinusoidal CW" ) );
    m_choiceExcitation->Append( _( "Dirac Impulse" ) );
    grid->Add( m_choiceExcitation, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Mesh density:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_choiceMeshDensity = new wxChoice( solverBox->GetStaticBox(), wxID_ANY );
    m_choiceMeshDensity->Append( _( "Coarse (\u03BB/12)" ) );
    m_choiceMeshDensity->Append( _( "Medium (\u03BB/20)" ) );
    m_choiceMeshDensity->Append( _( "Fine (\u03BB/30)" ) );
    m_choiceMeshDensity->Append( _( "Custom cell size" ) );
    grid->Add( m_choiceMeshDensity, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Custom cell size (mm):" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinCustomCell = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "0.25",
                                             wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.02, 10.0, 0.25, 0.05 );
    m_spinCustomCell->SetDigits( 3 );
    grid->Add( m_spinCustomCell, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Graded mesh ratio:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinGradedRatio = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "1.40",
                                              wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 1.1, 2.5, 1.4, 0.05 );
    m_spinGradedRatio->SetDigits( 2 );
    grid->Add( m_spinGradedRatio, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Airbox padding (mm):" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinAirboxPad = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "3.00",
                                            wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 0.5, 50.0, 3.0, 0.5 );
    m_spinAirboxPad->SetDigits( 2 );
    grid->Add( m_spinAirboxPad, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Boundary condition:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_choiceBoundary = new wxChoice( solverBox->GetStaticBox(), wxID_ANY );
    m_choiceBoundary->Append( _( "PML_8 (Absorbing)" ) );
    m_choiceBoundary->Append( _( "MUR (1st-order ABC)" ) );
    m_choiceBoundary->Append( _( "PEC (Electric Wall)" ) );
    m_choiceBoundary->Append( _( "PMC (Magnetic Wall)" ) );
    grid->Add( m_choiceBoundary, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "End criteria (dB):" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinEndCriteria = new wxSpinCtrlDouble( solverBox->GetStaticBox(), wxID_ANY, "-40.0",
                                              wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, -100.0, -10.0, -40.0, 5.0 );
    m_spinEndCriteria->SetDigits( 1 );
    grid->Add( m_spinEndCriteria, 1, wxEXPAND );

    grid->Add( new wxStaticText( solverBox->GetStaticBox(), wxID_ANY, _( "Max timesteps:" ) ),
               0, wxALIGN_CENTER_VERTICAL );
    m_spinMaxSteps = new wxSpinCtrl( solverBox->GetStaticBox(), wxID_ANY, "4000",
                                     wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, 200, 200000, 4000 );
    grid->Add( m_spinMaxSteps, 1, wxEXPAND );
    grid->AddSpacer( 1 );
    grid->AddSpacer( 1 );

    solverBox->Add( grid, 0, wxEXPAND | wxALL, 6 );
    rootSizer->Add( solverBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    // --- Section 3: Outputs ---
    wxStaticBoxSizer* outBox = new wxStaticBoxSizer( wxVERTICAL, this, _( "Simulation Outputs" ) );
    wxGridSizer*      outGrid = new wxGridSizer( 2, 2, 6, 12 );

    m_chkOutSParams    = new wxCheckBox( outBox->GetStaticBox(), wxID_ANY, _( "Compute S-parameters && port impedance" ) );
    m_chkOutTouchstone = new wxCheckBox( outBox->GetStaticBox(), wxID_ANY, _( "Enable Touchstone (.sNp) export" ) );
    m_chkOutFieldDump  = new wxCheckBox( outBox->GetStaticBox(), wxID_ANY, _( "Record 2D E-field magnitude preview" ) );
    m_chkOutCsxXml     = new wxCheckBox( outBox->GetStaticBox(), wxID_ANY, _( "Generate openEMS CSXCAD XML" ) );

    outGrid->Add( m_chkOutSParams, 0, wxEXPAND );
    outGrid->Add( m_chkOutTouchstone, 0, wxEXPAND );
    outGrid->Add( m_chkOutFieldDump, 0, wxEXPAND );
    outGrid->Add( m_chkOutCsxXml, 0, wxEXPAND );

    outBox->Add( outGrid, 0, wxEXPAND | wxALL, 6 );
    rootSizer->Add( outBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    SetSizerAndFit( rootSizer );

    m_choiceBackend->Bind( wxEVT_CHOICE, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onBackendChanged, this );
    m_chkGpuAutoFallback->Bind( wxEVT_CHECKBOX, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onBackendChanged, this );
    m_choiceMeshDensity->Bind( wxEVT_CHOICE, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onMeshDensityChanged, this );
    m_btnRefreshGpu->Bind( wxEVT_BUTTON, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onRefreshGpu, this );
    m_btnBrowseBin->Bind( wxEVT_BUTTON, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onBrowseBinary, this );
    m_btnDetectBin->Bind( wxEVT_BUTTON, &PANEL_PCBNEW_OPENEMS_PREFERENCES::onAutoDetectBinary, this );
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::refreshGpuDevices()
{
    int prevSel = m_choiceGpuDevice->GetSelection();
    m_choiceGpuDevice->Clear();
    m_gpuDevices = EnumerateGpuDevices();

    bool isDark = GetBackgroundColour().GetLuminance() < 0.5;

    if( m_gpuDevices.empty() )
    {
        m_choiceGpuDevice->Append( _( "No OpenCL GPU detected" ) );
        m_choiceGpuDevice->SetSelection( 0 );
        m_lblGpuStatus->SetLabel(
                _( "GPU Status: No compatible OpenCL GPU found — CPU Multi-thread will be used." ) );
        m_lblGpuStatus->SetForegroundColour( isDark ? wxColour( 240, 178, 72 ) : wxColour( 185, 110, 20 ) );
    }
    else
    {
        for( const GPU_DEVICE_INFO& dev : m_gpuDevices )
            m_choiceGpuDevice->Append( wxString::FromUTF8( dev.FormatDisplayLabel() ) );

        int sel = ( prevSel >= 0 && prevSel < static_cast<int>( m_gpuDevices.size() ) ) ? prevSel : 0;
        m_choiceGpuDevice->SetSelection( sel );
        const GPU_DEVICE_INFO& d = m_gpuDevices[sel];
        m_lblGpuStatus->SetLabel( wxString::Format(
                _( "GPU Ready: %s | Platform: %s | Driver: %s" ),
                wxString::FromUTF8( d.FormatDisplayLabel() ),
                wxString::FromUTF8( d.platformName ),
                wxString::FromUTF8( d.driverVersion ) ) );
        m_lblGpuStatus->SetForegroundColour( isDark ? wxColour( 88, 224, 138 ) : wxColour( 24, 128, 64 ) );
    }

    std::string detected = DetectExternalOpenEmsBinary();
    if( !detected.empty() )
    {
        m_lblBinStatus->SetLabel( wxString::Format( _( "Detected external openEMS: %s" ),
                                                    wxString::FromUTF8( detected ) ) );
        if( m_txtOpenEmsBin->GetValue().IsEmpty() )
            m_txtOpenEmsBin->SetValue( wxString::FromUTF8( detected ) );
    }
    else
    {
        m_lblBinStatus->SetLabel(
                _( "Built-in openEMS-compatible CPU/GPU FDTD engine active (external openEMS binary optional)." ) );
    }
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::updateControlStates()
{
    int  be          = m_choiceBackend->GetSelection();
    bool isCpuSingle = ( be == static_cast<int>( COMPUTE_BACKEND::CPU_SINGLE ) );
    bool isCpuMt     = ( be == static_cast<int>( COMPUTE_BACKEND::CPU_MULTI ) );
    bool isGpu       = ( be == static_cast<int>( COMPUTE_BACKEND::GPU_OPENCL ) );
    bool isCustom    = ( m_choiceMeshDensity->GetSelection() == static_cast<int>( MESH_DENSITY::CUSTOM ) );

    m_spinCpuThreads->Enable( isCpuMt || ( !isCpuSingle && m_chkGpuAutoFallback->GetValue() ) );
    m_choiceGpuDevice->Enable( isGpu && !m_gpuDevices.empty() );
    m_spinCustomCell->Enable( isCustom );
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::onBackendChanged( wxCommandEvent& )
{
    updateControlStates();
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::onMeshDensityChanged( wxCommandEvent& )
{
    updateControlStates();
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::onRefreshGpu( wxCommandEvent& )
{
    refreshGpuDevices();
    updateControlStates();
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::onBrowseBinary( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Select openEMS Executable" ), wxEmptyString, wxEmptyString,
                      wxFileSelectorDefaultWildcardStr, wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() == wxID_OK )
        m_txtOpenEmsBin->SetValue( dlg.GetPath() );
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::onAutoDetectBinary( wxCommandEvent& )
{
    std::string path = DetectExternalOpenEmsBinary();
    if( !path.empty() )
    {
        m_txtOpenEmsBin->SetValue( wxString::FromUTF8( path ) );
        m_lblBinStatus->SetLabel( wxString::Format( _( "Detected external openEMS: %s" ),
                                                    wxString::FromUTF8( path ) ) );
    }
    else
    {
        m_lblBinStatus->SetLabel(
                _( "External openEMS not found on PATH — built-in CPU/GPU FDTD solver will be used." ) );
    }
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::ResetPanel()
{
    GLOBAL_SETTINGS defaults;
    LoadFromSettings( defaults );
}


void PANEL_PCBNEW_OPENEMS_PREFERENCES::LoadFromSettings( const GLOBAL_SETTINGS& aSettings )
{
    m_choiceBackend->SetSelection(
            std::clamp( aSettings.backend, 0, static_cast<int>( COMPUTE_BACKEND::COUNT ) - 1 ) );
    m_spinCpuThreads->SetValue( aSettings.cpuThreads );

    if( !m_gpuDevices.empty() )
    {
        int idx = std::clamp( aSettings.gpuDeviceIndex, 0, static_cast<int>( m_gpuDevices.size() ) - 1 );
        m_choiceGpuDevice->SetSelection( idx );
    }

    m_chkGpuAutoFallback->SetValue( aSettings.gpuAutoFallback );
    m_txtOpenEmsBin->SetValue( aSettings.openEmsBinaryPath );

    m_spinFStart->SetValue( aSettings.fStartGHz );
    m_spinFStop->SetValue( aSettings.fStopGHz );
    m_spinFreqPoints->SetValue( aSettings.freqPoints );
    m_choiceExcitation->SetSelection(
            std::clamp( aSettings.excitationType, 0, static_cast<int>( EXCITATION_TYPE::COUNT ) - 1 ) );
    m_choiceMeshDensity->SetSelection(
            std::clamp( aSettings.meshDensity, 0, static_cast<int>( MESH_DENSITY::COUNT ) - 1 ) );
    m_spinCustomCell->SetValue( aSettings.customCellMm );
    m_spinGradedRatio->SetValue( aSettings.gradedMeshRatio );
    m_spinAirboxPad->SetValue( aSettings.airboxPaddingMm );
    m_choiceBoundary->SetSelection(
            std::clamp( aSettings.boundaryType, 0, static_cast<int>( BOUNDARY_TYPE::COUNT ) - 1 ) );
    m_spinEndCriteria->SetValue( aSettings.endCriteriaDb );
    m_spinMaxSteps->SetValue( aSettings.maxTimesteps );

    m_chkOutSParams->SetValue( aSettings.outputSParameters );
    m_chkOutTouchstone->SetValue( aSettings.outputTouchstone );
    m_chkOutFieldDump->SetValue( aSettings.outputFieldDump );
    m_chkOutCsxXml->SetValue( aSettings.outputCsxXml );

    updateControlStates();
}


bool PANEL_PCBNEW_OPENEMS_PREFERENCES::SaveToSettings( GLOBAL_SETTINGS& aSettings,
                                                       wxString* aErrorOut ) const
{
    GLOBAL_SETTINGS tmp   = aSettings;
    tmp.backend           = m_choiceBackend->GetSelection();
    tmp.cpuThreads        = m_spinCpuThreads->GetValue();
    tmp.gpuDeviceIndex    = m_gpuDevices.empty() ? 0 : std::max( 0, m_choiceGpuDevice->GetSelection() );
    tmp.gpuAutoFallback   = m_chkGpuAutoFallback->GetValue();
    tmp.openEmsBinaryPath = m_txtOpenEmsBin->GetValue().Trim( true ).Trim( false );
    tmp.fStartGHz         = m_spinFStart->GetValue();
    tmp.fStopGHz          = m_spinFStop->GetValue();
    tmp.freqPoints        = m_spinFreqPoints->GetValue();
    tmp.excitationType    = m_choiceExcitation->GetSelection();
    tmp.meshDensity       = m_choiceMeshDensity->GetSelection();
    tmp.customCellMm      = m_spinCustomCell->GetValue();
    tmp.gradedMeshRatio   = m_spinGradedRatio->GetValue();
    tmp.airboxPaddingMm   = m_spinAirboxPad->GetValue();
    tmp.boundaryType      = m_choiceBoundary->GetSelection();
    tmp.endCriteriaDb     = m_spinEndCriteria->GetValue();
    tmp.maxTimesteps      = m_spinMaxSteps->GetValue();
    tmp.outputSParameters = m_chkOutSParams->GetValue();
    tmp.outputTouchstone  = m_chkOutTouchstone->GetValue();
    tmp.outputFieldDump   = m_chkOutFieldDump->GetValue();
    tmp.outputCsxXml      = m_chkOutCsxXml->GetValue();

    std::string err;
    if( !tmp.Validate( err ) )
    {
        if( aErrorOut )
            *aErrorOut = wxString::FromUTF8( err );
        return false;
    }

    aSettings = tmp;
    return true;
}


bool PANEL_PCBNEW_OPENEMS_PREFERENCES::TransferDataToWindow()
{
    if( m_externalTarget )
    {
        LoadFromSettings( *m_externalTarget );
        return true;
    }

    if( PCBNEW_SETTINGS* cfg = GetAppSettings<PCBNEW_SETTINGS>( "pcbnew" ) )
        LoadFromSettings( cfg->m_OpenEms );

    return true;
}


bool PANEL_PCBNEW_OPENEMS_PREFERENCES::TransferDataFromWindow()
{
    wxString err;

    if( m_externalTarget )
    {
        if( !SaveToSettings( *m_externalTarget, &err ) )
        {
            wxMessageBox( err, _( "Invalid EM Simulator Settings" ), wxOK | wxICON_ERROR, this );
            return false;
        }
        return true;
    }

    if( PCBNEW_SETTINGS* cfg = GetAppSettings<PCBNEW_SETTINGS>( "pcbnew" ) )
    {
        if( !SaveToSettings( cfg->m_OpenEms, &err ) )
        {
            wxMessageBox( err, _( "Invalid EM Simulator Settings" ), wxOK | wxICON_ERROR, this );
            return false;
        }
        Pgm().GetSettingsManager().Save( cfg );
    }

    return true;
}


DIALOG_OPENEMS_SETTINGS::DIALOG_OPENEMS_SETTINGS( wxWindow* aParent, GLOBAL_SETTINGS& aSettings ) :
        DIALOG_SHIM( aParent, wxID_ANY, _( "EM Simulator (openEMS) Settings" ), wxDefaultPosition,
                     wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_settings( aSettings )
{
    wxBoxSizer* sizer = new wxBoxSizer( wxVERTICAL );

    m_panel = new PANEL_PCBNEW_OPENEMS_PREFERENCES( this, &m_settings );
    sizer->Add( m_panel, 1, wxEXPAND | wxALL, 4 );

    m_chkApplyGlobal = new wxCheckBox(
            this, wxID_ANY,
            _( "Also save as global KiCad Preferences (default: apply to this board's .kicad_ems only)" ) );
    m_chkApplyGlobal->SetValue( false );
    sizer->Add( m_chkApplyGlobal, 0, wxLEFT | wxRIGHT | wxTOP, 10 );

    wxStdDialogButtonSizer* btnSizer = CreateStdDialogButtonSizer( wxOK | wxCANCEL );
    sizer->Add( btnSizer, 0, wxEXPAND | wxALL, 8 );

    SetSizerAndFit( sizer );
    wxSize best = GetBestSize();
    SetMinSize( wxSize( std::max( best.x + 60, 780 ), std::max( best.y + 10, 625 ) ) );
    SetSize( GetMinSize() );
    CentreOnParent();
}


bool DIALOG_OPENEMS_SETTINGS::ApplyToGlobalPreferences() const
{
    return m_chkApplyGlobal && m_chkApplyGlobal->GetValue();
}


bool DIALOG_OPENEMS_SETTINGS::TransferDataToWindow()
{
    return m_panel ? m_panel->TransferDataToWindow() : true;
}


bool DIALOG_OPENEMS_SETTINGS::TransferDataFromWindow()
{
    return m_panel ? m_panel->TransferDataFromWindow() : true;
}

} // namespace OPENEMS
