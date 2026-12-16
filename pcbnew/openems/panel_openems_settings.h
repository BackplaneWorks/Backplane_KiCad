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

#pragma once

#include "openems_gpu_backend.h"
#include "openems_settings.h"

#include <dialog_shim.h>
#include <widgets/resettable_panel.h>

class wxButton;
class wxCheckBox;
class wxChoice;
class wxSpinCtrl;
class wxSpinCtrlDouble;
class wxStaticText;
class wxTextCtrl;

namespace OPENEMS
{

/**
 * Preferences panel under KiCad Preferences -> PCB Editor -> EM Simulator (openEMS).
 * Also embedded directly inside DIALOG_OPENEMS_SETTINGS for 100% consistent UI semantics.
 */
class PANEL_PCBNEW_OPENEMS_PREFERENCES : public RESETTABLE_PANEL
{
public:
    explicit PANEL_PCBNEW_OPENEMS_PREFERENCES( wxWindow* aParent,
                                               GLOBAL_SETTINGS* aExternalTarget = nullptr );
    ~PANEL_PCBNEW_OPENEMS_PREFERENCES() override = default;

    void ResetPanel() override;
    bool TransferDataToWindow() override;
    bool TransferDataFromWindow() override;

    void LoadFromSettings( const GLOBAL_SETTINGS& aSettings );
    bool SaveToSettings( GLOBAL_SETTINGS& aSettings, wxString* aErrorOut = nullptr ) const;

private:
    void buildUi();
    void refreshGpuDevices();
    void updateControlStates();
    void onBackendChanged( wxCommandEvent& aEvent );
    void onMeshDensityChanged( wxCommandEvent& aEvent );
    void onRefreshGpu( wxCommandEvent& aEvent );
    void onBrowseBinary( wxCommandEvent& aEvent );
    void onAutoDetectBinary( wxCommandEvent& aEvent );

    GLOBAL_SETTINGS*             m_externalTarget = nullptr;
    std::vector<GPU_DEVICE_INFO> m_gpuDevices;

    // Compute acceleration controls
    wxChoice*         m_choiceBackend      = nullptr;
    wxSpinCtrl*       m_spinCpuThreads     = nullptr;
    wxStaticText*     m_lblCpuHint         = nullptr;
    wxChoice*         m_choiceGpuDevice    = nullptr;
    wxButton*         m_btnRefreshGpu      = nullptr;
    wxStaticText*     m_lblGpuStatus       = nullptr;
    wxCheckBox*       m_chkGpuAutoFallback = nullptr;

    // openEMS runtime & solver controls
    wxTextCtrl*       m_txtOpenEmsBin      = nullptr;
    wxButton*         m_btnBrowseBin       = nullptr;
    wxButton*         m_btnDetectBin       = nullptr;
    wxStaticText*     m_lblBinStatus       = nullptr;

    wxSpinCtrlDouble* m_spinFStart         = nullptr;
    wxSpinCtrlDouble* m_spinFStop          = nullptr;
    wxSpinCtrl*       m_spinFreqPoints     = nullptr;
    wxChoice*         m_choiceExcitation   = nullptr;
    wxChoice*         m_choiceMeshDensity  = nullptr;
    wxSpinCtrlDouble* m_spinCustomCell     = nullptr;
    wxSpinCtrlDouble* m_spinGradedRatio    = nullptr;
    wxSpinCtrlDouble* m_spinAirboxPad      = nullptr;
    wxChoice*         m_choiceBoundary     = nullptr;
    wxSpinCtrlDouble* m_spinEndCriteria    = nullptr;
    wxSpinCtrl*       m_spinMaxSteps       = nullptr;

    // Output toggles
    wxCheckBox*       m_chkOutSParams      = nullptr;
    wxCheckBox*       m_chkOutTouchstone   = nullptr;
    wxCheckBox*       m_chkOutFieldDump    = nullptr;
    wxCheckBox*       m_chkOutCsxXml       = nullptr;
};


/**
 * Modal EM Simulator Settings dialog launched from OPENEMS_SIMULATOR_FRAME.
 */
class DIALOG_OPENEMS_SETTINGS : public DIALOG_SHIM
{
public:
    DIALOG_OPENEMS_SETTINGS( wxWindow* aParent, GLOBAL_SETTINGS& aSettings );

    bool TransferDataToWindow() override;
    bool TransferDataFromWindow() override;

    bool ApplyToGlobalPreferences() const;

private:
    GLOBAL_SETTINGS&                  m_settings;
    PANEL_PCBNEW_OPENEMS_PREFERENCES* m_panel          = nullptr;
    wxCheckBox*                       m_chkApplyGlobal = nullptr;
};

} // namespace OPENEMS
