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

#include "openems_board_extractor.h"
#include "openems_fdtd_solver.h"
#include "openems_field_canvas.h"
#include "openems_settings.h"

#include <kiway_player.h>

#include <atomic>
#include <memory>
#include <thread>
#include <vector>

class BOARD;
class EDA_ITEM;
class PCB_EDIT_FRAME;
class mpScaleBase;
class mpWindow;
class wxAuiManagerEvent;
class wxAuiNotebook;
class wxAuiToolBar;
class wxButton;
class wxCheckBox;
class wxCheckListBox;
class wxChoice;
class wxGauge;
class wxListCtrl;
class wxNotebook;
class wxStaticText;
class wxTextCtrl;

namespace OPENEMS
{

/**
 * Native KiCad wxAuiManager-based EM Simulator frame for openEMS (CPU & GPU accelerated),
 * mirroring Eeschema's SIMULATOR_FRAME conventions.
 */
class OPENEMS_SIMULATOR_FRAME : public KIWAY_PLAYER
{
public:
    OPENEMS_SIMULATOR_FRAME( KIWAY* aKiway, wxWindow* aParent );
    ~OPENEMS_SIMULATOR_FRAME() override;

    wxWindow* GetToolCanvas() const override { return nullptr; }

    /**
     * Synchronize board geometry & stackup from PCB_EDIT_FRAME.
     *
     * @param aUseSelection If true, switches scope to SELECTED_ITEMS and captures the live PCB selection.
     */
    void SyncFromBoard( bool aUseSelection );

    /**
     * Start a simulation asynchronously on the configured CPU or GPU compute backend.
     */
    void StartSimulation();

    /**
     * Request cancellation of an in-flight simulation.
     */
    void StopSimulation();

    /**
     * Open the EM Simulator Settings dialog (compute backend, GPU device, mesh, boundaries, sweep).
     */
    void ShowSettingsDialog();

    const PROJECT_SETUP& ProjectSetup() const { return m_setup; }
    void ApplyProjectSetup( const PROJECT_SETUP& aSetup )
    {
        m_setup = aSetup;
        SyncFromBoard( false );
    }

    bool IsSimulationRunning() const { return m_running.load(); }

    const SIMULATION_RESULT& GetLastResult() const { return m_lastResult; }

private:
    void buildMenuBar();
    void buildToolBar();
    void buildAuiPanes();
    wxWindow* buildSideNotebook( wxWindow* aParent );
    wxWindow* buildPlotNotebook( wxWindow* aParent );
    wxWindow* buildConsolePane( wxWindow* aParent );

    void loadProjectSetup();
    void saveProjectSetup();
    void refreshModelAndUi();
    void refreshPortsList();
    void refreshItemsList();
    void refreshStackupList();
    void refreshBackendBadge();
    void updateXmlPreview();
    void updatePlots();
    void populateSParamPlot();
    void populateImpedancePlot();
    void populatePhasePlot();
    void populateTimeDomainPlot();
    void appendConsoleLine( const wxString& aLine );
    void updateRunningStateUi( bool aRunning );
    void onAuiPaneClose( wxAuiManagerEvent& aEvent );
    void updatePlotHoverReadout( mpWindow* aPlot, const wxPoint& aPos );

    void onRun( wxCommandEvent& aEvent );
    void onStop( wxCommandEvent& aEvent );
    void onSettings( wxCommandEvent& aEvent );
    void onSyncSelection( wxCommandEvent& aEvent );
    void onAutoPorts( wxCommandEvent& aEvent );
    void onAddPort( wxCommandEvent& aEvent );
    void onEditPort( wxCommandEvent& aEvent );
    void onRemovePort( wxCommandEvent& aEvent );
    void onExportXml( wxCommandEvent& aEvent );
    void onExportTouchstone( wxCommandEvent& aEvent );
    void onSaveSetup( wxCommandEvent& aEvent );
    void onLoadSetup( wxCommandEvent& aEvent );
    void onZoomFit( wxCommandEvent& aEvent );
    void onScopeChanged( wxCommandEvent& aEvent );
    void onQuickBackendChanged( wxCommandEvent& aEvent );
    void onSignalToggle( wxCommandEvent& aEvent );
    void onToggleSidePane( wxCommandEvent& aEvent );
    void onToggleConsolePane( wxCommandEvent& aEvent );
    void onCloseWindow( wxCloseEvent& aEvent );

    // Custom events posted from the background FDTD worker thread
    void onWorkerLog( wxCommandEvent& aEvent );
    void onWorkerProgress( wxCommandEvent& aEvent );
    void onWorkerFinished( wxCommandEvent& aEvent );

    PCB_EDIT_FRAME* getPcbEditFrame() const;
    BOARD*          getActiveBoard() const;
    GLOBAL_SETTINGS getActiveSolverSettings() const;
    void            setActiveSolverSettings( const GLOBAL_SETTINGS& aSettings, bool aUpdateGlobal );

    // State
    PROJECT_SETUP               m_setup;
    BOARD_EM_MODEL              m_model;
    SIMULATION_RESULT           m_lastResult;
    std::vector<const EDA_ITEM*> m_capturedSelection;
    std::string                 m_loadedBoardPath;

    // Background worker
    std::thread                 m_worker;
    std::atomic<bool>           m_running{ false };
    std::atomic<bool>           m_cancelRequested{ false };
    std::shared_ptr<SIMULATION_RESULT> m_pendingResult;

    // UI widgets
    wxAuiToolBar*         m_toolbar            = nullptr;
    wxChoice*             m_choiceQuickBackend = nullptr;
    wxNotebook*           m_sideNotebook       = nullptr;
    wxAuiNotebook*        m_plotNotebook       = nullptr;

    // Setup & Ports tab
    wxChoice*             m_choiceScope        = nullptr;
    wxStaticText*         m_lblScopeSummary    = nullptr;
    wxListCtrl*           m_listPorts          = nullptr;
    wxListCtrl*           m_listItems          = nullptr;
    wxButton*             m_btnAddPort         = nullptr;
    wxButton*             m_btnEditPort        = nullptr;
    wxButton*             m_btnRemovePort      = nullptr;
    wxButton*             m_btnAutoPorts       = nullptr;

    // Signals tab
    wxCheckListBox*       m_checkSignals       = nullptr;
    wxStaticText*         m_lblMetrics         = nullptr;

    // Stackup tab
    wxListCtrl*           m_listStackup        = nullptr;

    // Plot tabs
    mpWindow*             m_plotSParams        = nullptr;
    mpWindow*             m_plotImpedance      = nullptr;
    mpWindow*             m_plotPhase          = nullptr;
    mpWindow*             m_plotTimeDomain     = nullptr;
    mpScaleBase*          m_sParamScaleX       = nullptr;
    mpScaleBase*          m_impScaleX          = nullptr;
    mpScaleBase*          m_phaseScaleX        = nullptr;
    mpScaleBase*          m_timeScaleX         = nullptr;
    wxStaticText*         m_lblCursorReadout   = nullptr;
    OPENEMS_FIELD_CANVAS* m_fieldCanvas        = nullptr;
    wxCheckBox*           m_chkShowMesh        = nullptr;
    wxCheckBox*           m_chkShowCopper      = nullptr;
    wxCheckBox*           m_chkShowField       = nullptr;
    wxCheckBox*           m_chkShowPorts       = nullptr;
    wxCheckBox*           m_chkLogScale        = nullptr;
    wxTextCtrl*           m_txtXmlPreview      = nullptr;

    // Console pane
    wxStaticText*         m_lblBackendBadge    = nullptr;
    wxStaticText*         m_lblProgressStatus  = nullptr;
    wxGauge*              m_gaugeProgress      = nullptr;
    wxTextCtrl*           m_txtConsole         = nullptr;
};

} // namespace OPENEMS
