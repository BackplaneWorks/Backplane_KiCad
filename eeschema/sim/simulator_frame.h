/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2016-2023 CERN
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * @author Tomasz Wlostowski <tomasz.wlostowski@cern.ch>
 * @author Maciej Suminski <maciej.suminski@cern.ch>
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#ifndef SIMULATOR_FRAME_H
#define SIMULATOR_FRAME_H


#include <sim/simulator_frame_ui_base.h>
#include <sim/sim_types.h>

#include <kiway_player.h>
#include <dialogs/dialog_sim_command.h>
#include <reporter.h>

#include <wx/event.h>

#include <list>
#include <memory>
#include <map>
#include <vector>

class SCH_EDIT_FRAME;
class SCH_SYMBOL;
class SIMULATOR_FRAME_UI;
class SIM_CONSOLE_REPORTER;
class SIM_FRAME_STATE_LISTENER;
class ACTION_TOOLBAR;
class SPICE_SIMULATOR;


struct SIM_CONSOLE_ENTRY
{
    SEVERITY severity;
    wxString text;
};


/// @return \a aSignal without its " (gain)", " (phase)" or " (amplitude)" suffix.
wxString SimSignalBaseName( const wxString& aSignal );


/**
 * Simple error container for failure to init the simulation engine
 * and ultimately abort the frame construction
 */
class SIMULATOR_INIT_ERR : public std::runtime_error
{
public:
    explicit SIMULATOR_INIT_ERR( const std::string& what_arg )
        : std::runtime_error(what_arg) {}
};


/**
 *
 * The SIMULATOR_FRAME holds the main user-interface for running simulations.
 *
 * It contains a workbook with multiple tabs, each tab holding a SIM_PLOT_TAB, a specific
 * simulation command (.TRAN, .AC, etc.), and simulation settings (save all currents, etc.).
 *
 * Each plot can have multiple TRACEs.  While internally each TRACE can have multiple cursors,
 * the GUI supports only two cursors (and a differential cursor) for each plot.
 *
 * TRACEs are identified by a signal (V(OUT), I(R2), etc.) and a type (SPT_VOLTAGE, SPT_AC_PHASE,
 * etc.).
 *
 * The simulator outputs simple signals in a vector of the same name.  Complex signals (such as
 * V(OUT) / V(IN)) are stored in vectors of the format "user%d".
 *
 */


class SIMULATOR_FRAME : public KIWAY_PLAYER
{
public:
    SIMULATOR_FRAME( KIWAY* aKiway, wxWindow* aParent );
    ~SIMULATOR_FRAME();

    /**
     * Check and load the current netlist into the simulator.
     * @return true if document is fully annotated and netlist was loaded successfully.
     */
    bool LoadSimulator( const wxString& aSimCommand, unsigned aSimOptions );

    /**
     * Re-send the current command and settings to the simulator.  Use the existing netlist.
     */
    void ReloadSimulator( const wxString& aSimCommand, unsigned aSimOptions );

    void StartSimulation();

    /**
     * Create a new plot tab for a given simulation type.
     *
     * @param aSimCommand is requested simulation command.
     */
    SIM_TAB* NewSimTab( const wxString& aSimCommand );

    /**
     * Shows a dialog for editing the current tab's simulation command, or creating a new tab
     * with a different simulation command type.
     */
    bool EditAnalysis();

    /**
     * @return the list of vectors (signals) in the current simulation results.
     */
    const std::vector<wxString> SimPlotVectors();

    /**
     * @return the list of schematic signals + any user defined signals.
     */
    const std::vector<wxString> Signals();

    /// @return the schematic signals without the user defined ones.
    const std::vector<wxString>& NativeSignals();

    /// @return the schematic net names.
    const std::vector<wxString>& Netnames();

    /// @return the component voltages, such as "V(R1)".
    std::vector<wxString> DeviceVoltages();

    const std::map<int, wxString>& UserDefinedSignals();

    void SetUserDefinedSignals( const std::map<int, wxString>& aSignals );

    /**
     * Add a voltage trace for a given net to the current plot.
     *
     * @param aNetName is the net name for which a voltage plot should be created.
     */
    void AddVoltageTrace( const wxString& aNetName );

    /**
     * Add a current trace for a given device to the current plot.
     *
     * @param aDeviceName is the device name (e.g. R1, C1).
     */
    void AddCurrentTrace( const wxString& aDeviceName );

    /**
     * Add a tuner for a symbol.
     */
    void AddTuner( const SCH_SHEET_PATH& aSheetPath, SCH_SYMBOL* aSymbol );

    /**
     * Return the current tab (or NULL if there is none).
     */
    SIM_TAB* GetCurrentSimTab() const;

    void ToggleSimConsole();

    void ToggleSimSidePanel();

    /**
     * Toggle dark-mode of the plot tabs.
     */
    void ToggleDarkModePlots();

    /**
     * Toggle the current S-parameter tab between Smith chart and amplitude/phase views.
     */
    void ToggleSmithChart();

    void ShowChangedLanguage() override;

    /**
     * Load plot, signal, cursor, measurement, etc. settings from a file.
     */
    // Backplane (sim-frame, sim-run) ---------------------------------------------------------

    /**
     * A message the Simulator would put in a message box.  Embedded it goes to the info bar and to
     * the host (ET_NOTICE, kind "simulation"), never into a modal box over the pane; otherwise it
     * is the box it always was.
     */
    void ShowSimMessage( const wxString& aMessage, const wxString& aExtra, bool aError );

    /**
     * Run aCommand as this window's own run, for an API client (RunSimulation.show): the tab of
     * the same analysis type (else a new one) takes the command and the options and is selected;
     * the circuit takes this run's overrides and directives.
     *
     * @return false when the run did not start (the netlist failed, a run is in progress)
     */
    bool StartApiRun( const wxString& aCommand, unsigned aOptions,
                      std::map<wxString, std::vector<NETLIST_EXPORTER_SPICE::FIELD_OVERRIDE>> aOverrides,
                      std::vector<wxString> aDirectives );

    /// The run of StartApiRun ended: plot aSignals ("V(/out)", "I(R1)") and forget its overrides
    void EndApiRun( const std::vector<wxString>& aSignals );

    /// An API run that did not go through this window ended: the simulator holds its circuit.
    /// Take this window's own back, quietly, so a tuner or a cursor works on its tab again.
    void RestoreAfterApiRun();

    /// The workbook as the window has it now, written to aPath; nothing else changes (not the
    /// project's workbook name, not the modified mark)
    bool WriteWorkbookCopy( const wxString& aPath );

    bool IsWorkbookModified() const { return m_workbookModified; }

    /// The workbook is this window's document: what FrameInfo.modified and Close{fail_if_modified} see
    bool IsContentModified() const override { return m_workbookModified; }

    /// True while a just opened or just loaded workbook's tabs are still being laid out (until
    /// a second after the window is first on screen): what the plots report then is not an edit
    bool IsSettling() const;

    /// The references being tuned in this window
    std::vector<wxString> TunerRefs() const;

    bool LoadWorkbook( const wxString& aPath );

    /**
     * Save plot, signal, cursor, measurement, etc. settings to a file.
     */
    bool SaveWorkbook( const wxString& aPath );

    void LoadSettings( APP_SETTINGS_BASE* aCfg ) override;

    void SaveSettings( APP_SETTINGS_BASE* aCfg ) override;

    void CommonSettingsChanged( int aFlags ) override;

    WINDOW_SETTINGS* GetWindowSettings( APP_SETTINGS_BASE* aCfg ) override;

    SCH_EDIT_FRAME* GetSchematicFrame() const { return m_schematicFrame; }

    std::shared_ptr<SPICE_CIRCUIT_MODEL> GetCircuitModel() const { return m_circuitModel; }

    std::shared_ptr<SPICE_SIMULATOR> GetSimulator() const { return m_simulator; }

    wxString GetCurrentSimCommand() const;
    SIM_TYPE GetCurrentSimType() const;
    int GetCurrentOptions() const;

    bool SimFinished() const { return m_simFinished; }

    std::vector<SIM_CONSOLE_ENTRY> TakeSimReportEntries();

    // Simulator doesn't host a canvas
    wxWindow* GetToolCanvas() const override { return nullptr; }

    /**
     * Set the main window title bar text.
     */
    void UpdateTitle();

    void OnModify() override;

    DECLARE_EVENT_TABLE()

private:
    void setupTools();
    void doReCreateMenuBar() override;

    void setupUIConditions() override;

    void showNetlistErrors( const WX_STRING_REPORTER& aReporter );

    /// Free a tab's previous ngspice plot (and its noise companion) so reruns don't leak.
    void destroyTabPlot( SIM_TAB* aSimTab );

    bool canCloseWindow( wxCloseEvent& aEvent ) override;
    void doCloseWindow() override;

    void onUpdateSim( wxCommandEvent& aEvent );
    void onSimStarted( wxCommandEvent& aEvent );
    void onSimFinished( wxCommandEvent& aEvent );

    void onExit( wxCommandEvent& event );

private:
    SCH_EDIT_FRAME*                      m_schematicFrame;
    ACTION_TOOLBAR*                      m_toolBar;
    SIMULATOR_FRAME_UI*                  m_ui;

    std::shared_ptr<SPICE_SIMULATOR>     m_simulator;
    SIM_CONSOLE_REPORTER*                m_consoleReporter;
    SIM_FRAME_STATE_LISTENER*            m_stateListener;
    std::shared_ptr<SPICE_CIRCUIT_MODEL> m_circuitModel;

    bool                                 m_simFinished;
    wxLongLong                           m_settledAt = 0;        ///< 0: not on screen since the load
    bool                                 m_apiRun = false;       ///< StartSimulation is an API client's
    bool                                 m_runStarted = false;   ///< the last StartSimulation ran ngspice
    bool                                 m_workbookModified;
};

// Commands
wxDECLARE_EVENT( EVT_SIM_UPDATE, wxCommandEvent );

// Notifications
wxDECLARE_EVENT( EVT_SIM_STARTED, wxCommandEvent );
wxDECLARE_EVENT( EVT_SIM_FINISHED, wxCommandEvent );

#endif // SIMULATOR_FRAME_H
