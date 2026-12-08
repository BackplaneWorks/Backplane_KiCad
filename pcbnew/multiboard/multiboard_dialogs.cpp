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

#include "multiboard_dialogs.h"
#include "multiboard_reports.h"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dataview.h>
#include <wx/filedlg.h>
#include <wx/grid.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/stattext.h>
#include <wx/statline.h>
#include <wx/textctrl.h>

#include <fstream>


namespace
{
enum COL
{
    COL_TYPE,
    COL_FROM_BOARD,
    COL_FROM_CONN,
    COL_FROM_PIN,
    COL_FROM_NET,
    COL_ARROW,
    COL_TO_BOARD,
    COL_TO_CONN,
    COL_TO_PIN,
    COL_TO_NET,
    COL_SYSTEM_NET,
    COL_STATUS,
    COL_COUNT
};


wxColour statusColour( MB_LINK_STATUS aStatus )
{
    switch( aStatus )
    {
    case MB_LINK_STATUS::OK:            return wxColour( 210, 240, 210 );
    case MB_LINK_STATUS::SPARE:         return wxColour( 232, 232, 232 );
    case MB_LINK_STATUS::AUTO_NAMED:    return wxColour( 210, 228, 255 );
    case MB_LINK_STATUS::UNCONNECTED:   return wxColour( 255, 236, 200 );
    case MB_LINK_STATUS::NET_CONFLICT:  return wxColour( 255, 226, 170 );
    case MB_LINK_STATUS::POWER_SHORT:
    case MB_LINK_STATUS::RAIL_CONFLICT:
    case MB_LINK_STATUS::MISSING_PIN:   return wxColour( 255, 195, 195 );
    }

    return *wxWHITE;
}


wxString netText( const std::string& aNet )
{
    if( aNet.empty() )
        return _( "<no net>" );

    wxString net = wxString::FromUTF8( aNet );
    return net.AfterLast( '/' );
}


wxString connectionLabel( const MB_CONNECTION& aConn )
{
    return wxString::Format( wxT( "%s  %s %s  →  %s %s" ),
                             wxString::FromUTF8( MbConnectionTypeLabel( aConn.type ) ),
                             wxString::FromUTF8( aConn.from_module ),
                             wxString::FromUTF8( aConn.from_entry ),
                             wxString::FromUTF8( aConn.to_module ),
                             wxString::FromUTF8( aConn.to_entry ) );
}
} // namespace


// ---------------------------------------------------------------------------------------------
// Connection Manager
// ---------------------------------------------------------------------------------------------

DIALOG_MB_CONNECTION_MANAGER::DIALOG_MB_CONNECTION_MANAGER( wxWindow* aParent, MB_SYSTEM& aSystem,
                                                            const MB_LIVE* aLive,
                                                            const std::string& aFocusConnection ) :
        DIALOG_SHIM( aParent, wxID_ANY, _( "Connection Manager" ), wxDefaultPosition,
                     wxSize( 1320, 760 ), wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_system( aSystem ),
        m_live( aLive )
{
    auto* top = new wxBoxSizer( wxVERTICAL );

    auto* filterRow = new wxBoxSizer( wxHORIZONTAL );
    filterRow->Add( new wxStaticText( this, wxID_ANY, _( "Show:" ) ), 0,
                    wxALIGN_CENTER_VERTICAL | wxRIGHT, 6 );
    m_filter = new wxChoice( this, wxID_ANY );
    m_filter->Append( _( "All connections" ) );

    for( const MB_CONNECTION& c : m_system.connections )
        m_filter->Append( connectionLabel( c ) );

    m_filter->Append( _( "Only pins with problems" ) );
    m_filter->SetSelection( 0 );

    for( size_t i = 0; i < m_system.connections.size(); ++i )
    {
        if( m_system.connections[i].uuid == aFocusConnection )
            m_filter->SetSelection( int( i ) + 1 );
    }

    filterRow->Add( m_filter, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, 16 );
    m_summary = new wxStaticText( this, wxID_ANY, wxEmptyString );
    filterRow->Add( m_summary, 1, wxALIGN_CENTER_VERTICAL );
    top->Add( filterRow, 0, wxEXPAND | wxALL, 8 );

    auto* splitter = new wxSplitterWindow( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                           wxSP_LIVE_UPDATE | wxSP_3DSASH );
    splitter->SetMinimumPaneSize( 80 );

    m_grid = new wxGrid( splitter, wxID_ANY );
    m_grid->CreateGrid( 0, COL_COUNT );
    m_grid->SetRowLabelSize( 0 );
    m_grid->SetColLabelSize( 26 );
    m_grid->EnableDragRowSize( false );
    m_grid->SetSelectionMode( wxGrid::wxGridSelectRows );

    const wxString headers[COL_COUNT] = { _( "Type" ),    _( "From Board" ), _( "Connector" ),
                                          _( "Pin" ),     _( "Net" ),        wxT( "" ),
                                          _( "To Board" ), _( "Connector" ), _( "Pin" ),
                                          _( "Net" ),     _( "System Net" ), _( "Status" ) };
    const int widths[COL_COUNT] = { 62, 84, 74, 40, 196, 26, 84, 74, 96, 196, 150, 176 };

    for( int c = 0; c < COL_COUNT; ++c )
    {
        m_grid->SetColLabelValue( c, headers[c] );
        m_grid->SetColSize( c, widths[c] );
    }

    m_ercList = new wxListCtrl( splitter, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                wxLC_REPORT | wxLC_SINGLE_SEL );
    m_ercList->AppendColumn( _( "Severity" ), wxLIST_FORMAT_LEFT, 80 );
    m_ercList->AppendColumn( _( "Check" ), wxLIST_FORMAT_LEFT, 190 );
    m_ercList->AppendColumn( _( "Description" ), wxLIST_FORMAT_LEFT, 1000 );

    splitter->SplitHorizontally( m_grid, m_ercList, 470 );
    splitter->SetSashGravity( 0.75 );
    top->Add( splitter, 1, wxEXPAND | wxLEFT | wxRIGHT, 8 );

    auto* hint = new wxStaticText( this, wxID_ANY,
            _( "Edit a \"To Pin\" cell to swap pins: the pin you pick trades places with the one "
               "it replaces. Cells are coloured by status; ERC findings for the selected "
               "connection are listed below." ) );
    hint->SetForegroundColour( wxColour( 90, 90, 90 ) );
    top->Add( hint, 0, wxEXPAND | wxALL, 8 );

    auto* buttons = new wxBoxSizer( wxHORIZONTAL );
    auto* swap = new wxButton( this, wxID_ANY, _( "Swap Pins..." ) );
    auto* reset = new wxButton( this, wxID_ANY, _( "Reset to 1:1" ) );
    auto* importBtn = new wxButton( this, wxID_ANY, _( "Import Changes..." ) );
    auto* updateBtn = new wxButton( this, wxID_ANY, _( "Update Child Boards..." ) );
    auto* exportBtn = new wxButton( this, wxID_ANY, _( "Export CSV..." ) );
    buttons->Add( swap, 0, wxRIGHT, 6 );
    buttons->Add( reset, 0, wxRIGHT, 18 );
    buttons->Add( importBtn, 0, wxRIGHT, 6 );
    buttons->Add( updateBtn, 0, wxRIGHT, 18 );
    buttons->Add( exportBtn, 0, wxRIGHT, 6 );
    buttons->AddStretchSpacer();
    buttons->Add( new wxButton( this, wxID_OK, _( "&Close" ) ), 0 );
    top->Add( buttons, 0, wxEXPAND | wxALL, 8 );

    SetSizer( top );

    m_filter->Bind( wxEVT_CHOICE, &DIALOG_MB_CONNECTION_MANAGER::onFilter, this );
    m_grid->Bind( wxEVT_GRID_CELL_CHANGED, &DIALOG_MB_CONNECTION_MANAGER::onCellChanged, this );
    m_grid->Bind( wxEVT_GRID_SELECT_CELL, &DIALOG_MB_CONNECTION_MANAGER::onSelectCell, this );
    swap->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::onSwap, this );
    reset->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::onReset, this );
    exportBtn->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::onExport, this );
    importBtn->Bind( wxEVT_BUTTON,
                     [this]( wxCommandEvent& )
                     {
                         if( OnImportChanges )
                         {
                             OnImportChanges();
                             rebuild();
                         }
                     } );
    updateBtn->Bind( wxEVT_BUTTON,
                     [this]( wxCommandEvent& )
                     {
                         if( OnUpdateChildren )
                         {
                             OnUpdateChildren();
                             rebuild();
                         }
                     } );

    rebuild();
    finishDialogSettings();
    SetSize( FromDIP( wxSize( 1320, 760 ) ) );
}


void DIALOG_MB_CONNECTION_MANAGER::rebuild()
{
    m_rows = MbConnectionRows( m_system );
    m_erc = MbRunErc( m_system, m_live );
    fillRows();
    fillErc();
}


void DIALOG_MB_CONNECTION_MANAGER::fillRows()
{
    const int sel = m_filter->GetSelection();
    const int conns = int( m_system.connections.size() );

    m_visibleRows.clear();

    for( size_t i = 0; i < m_rows.size(); ++i )
    {
        const MB_LINK_ROW& r = m_rows[i];

        if( sel >= 1 && sel <= conns && r.connection != size_t( sel - 1 ) )
            continue;

        if( sel == conns + 1 && ( r.status == MB_LINK_STATUS::OK || r.status == MB_LINK_STATUS::SPARE ) )
            continue;

        m_visibleRows.push_back( i );
    }

    m_grid->BeginBatch();

    if( m_grid->GetNumberRows() )
        m_grid->DeleteRows( 0, m_grid->GetNumberRows() );

    m_grid->AppendRows( int( m_visibleRows.size() ) );

    int problems = 0;

    for( const MB_LINK_ROW& r : m_rows )
        problems += r.status != MB_LINK_STATUS::OK && r.status != MB_LINK_STATUS::SPARE
                    && r.status != MB_LINK_STATUS::AUTO_NAMED;

    for( int row = 0; row < int( m_visibleRows.size() ); ++row )
    {
        const MB_LINK_ROW&   r = m_rows[m_visibleRows[row]];
        const MB_CONNECTION& c = m_system.connections[r.connection];
        const wxString       values[COL_COUNT] = {
            wxString::FromUTF8( MbConnectionTypeLabel( r.type ) ),
            wxString::FromUTF8( r.from_module ), wxString::FromUTF8( r.from_entry ),
            wxString::FromUTF8( r.from_pin ),    netText( r.from_net ),
            wxT( "⇄" ),
            wxString::FromUTF8( r.to_module ),   wxString::FromUTF8( r.to_entry ),
            wxString::FromUTF8( r.to_pin ),      netText( r.to_net ),
            wxString::FromUTF8( r.system_net ),
            wxString::FromUTF8( MbLinkStatusLabel( r.status ) )
        };

        for( int col = 0; col < COL_COUNT; ++col )
        {
            m_grid->SetCellValue( row, col, values[col] );
            m_grid->SetReadOnly( row, col, col != COL_TO_PIN );
            m_grid->SetCellBackgroundColour( row, col, row % 2 ? wxColour( 248, 248, 248 )
                                                               : *wxWHITE );
        }

        m_grid->SetCellAlignment( row, COL_ARROW, wxALIGN_CENTER, wxALIGN_CENTER );
        m_grid->SetCellBackgroundColour( row, COL_STATUS, statusColour( r.status ) );

        if( r.status != MB_LINK_STATUS::OK && r.status != MB_LINK_STATUS::SPARE )
        {
            m_grid->SetCellBackgroundColour( row, COL_FROM_NET, statusColour( r.status ) );
            m_grid->SetCellBackgroundColour( row, COL_TO_NET, statusColour( r.status ) );
        }

        // Pin-swap editor: any pin of the "to" connector.
        if( const MB_ENTRY* to = m_system.FindEntry( c.to_module, c.to_entry ) )
        {
            wxArrayString pins;

            for( const MB_PIN& p : to->pins )
                pins.Add( wxString::FromUTF8( p.number ) );

            m_grid->SetCellEditor( row, COL_TO_PIN, new wxGridCellChoiceEditor( pins ) );
        }

        bool swapped = false;

        for( const MB_PIN_LINK& link : c.pins )
        {
            if( link.from_pin == r.from_pin && link.to_pin != r.from_pin )
                swapped = true;
        }

        if( swapped )
        {
            m_grid->SetCellTextColour( row, COL_TO_PIN, wxColour( 0, 70, 200 ) );
            m_grid->SetCellValue( row, COL_TO_PIN, values[COL_TO_PIN] + _( "  (swapped)" ) );
        }
    }

    m_grid->EndBatch();

    m_summary->SetLabel( wxString::Format( _( "%zu boards, %zu connections, %zu pin links, "
                                              "%d with problems" ),
                                           m_system.modules.size(), m_system.connections.size(),
                                           m_rows.size(), problems ) );
}


int DIALOG_MB_CONNECTION_MANAGER::selectedConnection() const
{
    const int row = m_grid->GetGridCursorRow();

    if( row >= 0 && row < int( m_visibleRows.size() ) )
        return int( m_rows[m_visibleRows[row]].connection );

    const int sel = m_filter->GetSelection();

    if( sel >= 1 && sel <= int( m_system.connections.size() ) )
        return sel - 1;

    return -1;
}


void DIALOG_MB_CONNECTION_MANAGER::fillErc()
{
    m_ercList->DeleteAllItems();

    const int         conn = selectedConnection();
    const std::string uuid = conn >= 0 ? m_system.connections[conn].uuid : std::string();
    long              row = 0;

    for( const MB_ERC_ITEM& item : m_erc )
    {
        if( !uuid.empty() && item.connection != uuid && !item.connection.empty() )
            continue;

        const bool error = item.severity == MB_SEVERITY::ERROR;
        m_ercList->InsertItem( row, error ? _( "Error" ) : _( "Warning" ) );
        m_ercList->SetItem( row, 1, wxString::FromUTF8( MbErcCodeTitle( item.code ) ) );
        m_ercList->SetItem( row, 2, wxString::FromUTF8( item.message ) );
        m_ercList->SetItemBackgroundColour( row, error ? wxColour( 255, 220, 220 )
                                                       : wxColour( 255, 240, 210 ) );
        row++;
    }

    if( row == 0 )
    {
        m_ercList->InsertItem( 0, _( "OK" ) );
        m_ercList->SetItem( 0, 2, _( "No cross-board ERC findings for this selection." ) );
    }
}


void DIALOG_MB_CONNECTION_MANAGER::onCellChanged( wxGridEvent& aEvent )
{
    const int row = aEvent.GetRow();

    if( aEvent.GetCol() != COL_TO_PIN || row < 0 || row >= int( m_visibleRows.size() ) )
        return;

    const MB_LINK_ROW r = m_rows[m_visibleRows[row]];
    MB_CONNECTION&    c = m_system.connections[r.connection];
    const wxString    picked = m_grid->GetCellValue( row, COL_TO_PIN ).BeforeFirst( ' ' );
    const MB_ENTRY*   from = m_system.FindEntry( c.from_module, c.from_entry );

    if( c.SwapToPins( from, r.to_pin, picked.ToStdString() ) )
        m_modified = true;

    CallAfter( [this]() { rebuild(); } );
}


void DIALOG_MB_CONNECTION_MANAGER::onSelectCell( wxGridEvent& aEvent )
{
    aEvent.Skip();
    CallAfter( [this]() { fillErc(); } );
}


void DIALOG_MB_CONNECTION_MANAGER::onFilter( wxCommandEvent& )
{
    fillRows();
    fillErc();
}


void DIALOG_MB_CONNECTION_MANAGER::onSwap( wxCommandEvent& )
{
    wxArrayInt rows = m_grid->GetSelectedRows();

    if( rows.size() != 2 )
    {
        wxMessageBox( _( "Select exactly two rows of the same connection to swap their \"To\" pins." ),
                      _( "Swap Pins" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    const MB_LINK_ROW a = m_rows[m_visibleRows[rows[0]]];
    const MB_LINK_ROW b = m_rows[m_visibleRows[rows[1]]];

    if( a.connection != b.connection )
    {
        wxMessageBox( _( "Both rows must belong to the same connection." ), _( "Swap Pins" ),
                      wxOK | wxICON_WARNING, this );
        return;
    }

    MB_CONNECTION& c = m_system.connections[a.connection];

    if( c.SwapToPins( m_system.FindEntry( c.from_module, c.from_entry ), a.to_pin, b.to_pin ) )
        m_modified = true;

    rebuild();
}


void DIALOG_MB_CONNECTION_MANAGER::onReset( wxCommandEvent& )
{
    const int conn = selectedConnection();

    if( conn < 0 )
        return;

    m_system.connections[conn].pins.clear();
    m_modified = true;
    rebuild();
}


void DIALOG_MB_CONNECTION_MANAGER::onExport( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Export Connections" ), wxEmptyString, wxT( "connections.csv" ),
                      _( "CSV files (*.csv)|*.csv" ), wxFD_SAVE | wxFD_OVERWRITE_PROMPT );

    if( dlg.ShowModal() != wxID_OK )
        return;

    std::ofstream out( dlg.GetPath().ToStdString() );
    out << MbFormatConnectionsCsv( m_system );
}


// ---------------------------------------------------------------------------------------------
// ECO preview
// ---------------------------------------------------------------------------------------------

DIALOG_MB_ECO::DIALOG_MB_ECO( wxWindow* aParent, const wxString& aTitle, const wxString& aHeading,
                              std::vector<MB_ECO_ACTION> aActions,
                              std::function<wxString( const std::vector<MB_ECO_ACTION>& )> aExecute ) :
        DIALOG_SHIM( aParent, wxID_ANY, aTitle, wxDefaultPosition, wxSize( 1400, 640 ),
                     wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_actions( std::move( aActions ) ),
        m_execute( std::move( aExecute ) )
{
    auto* top = new wxBoxSizer( wxVERTICAL );
    auto* heading = new wxStaticText( this, wxID_ANY, aHeading );
    heading->SetFont( heading->GetFont().Bold() );
    top->Add( heading, 0, wxALL, 8 );

    m_list = new wxDataViewListCtrl( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                     wxDV_ROW_LINES | wxDV_VERT_RULES );
    m_list->AppendToggleColumn( _( "Apply" ), wxDATAVIEW_CELL_ACTIVATABLE, 56 );
    m_list->AppendTextColumn( _( "Action" ), wxDATAVIEW_CELL_INERT, 130 );
    m_list->AppendTextColumn( _( "Board" ), wxDATAVIEW_CELL_INERT, 90 );
    m_list->AppendTextColumn( _( "Connector / Pin" ), wxDATAVIEW_CELL_INERT, 120 );
    m_list->AppendTextColumn( _( "Before" ), wxDATAVIEW_CELL_INERT, 230 );
    m_list->AppendTextColumn( _( "After" ), wxDATAVIEW_CELL_INERT, 230 );
    m_list->AppendTextColumn( _( "Affects" ), wxDATAVIEW_CELL_INERT, 380 );

    for( const MB_ECO_ACTION& a : m_actions )
    {
        wxString kind;

        switch( a.kind )
        {
        case MB_ECO_KIND::ADD_ENTRY:    kind = _( "Add entry" );    break;
        case MB_ECO_KIND::REMOVE_ENTRY: kind = _( "Remove entry" ); break;
        case MB_ECO_KIND::UPDATE_ENTRY: kind = _( "Update entry" ); break;
        case MB_ECO_KIND::RENAME_NET:   kind = _( "Rename net" );   break;
        case MB_ECO_KIND::ASSIGN_NET:   kind = _( "Connect pad" );  break;
        }

        wxVector<wxVariant> row;
        row.push_back( wxVariant( a.enabled ) );
        row.push_back( wxVariant( kind ) );
        row.push_back( wxVariant( wxString::FromUTF8( a.module ) ) );
        row.push_back( wxVariant( wxString::FromUTF8( a.entry )
                                  + ( a.pin.empty() ? wxString() : wxT( "." ) + wxString::FromUTF8( a.pin ) ) ) );
        row.push_back( wxVariant( a.before.empty() ? wxString( wxT( "—" ) )
                                                   : wxString::FromUTF8( a.before ) ) );
        row.push_back( wxVariant( a.after.empty() ? wxString( wxT( "—" ) )
                                                  : wxString::FromUTF8( a.after ) ) );
        row.push_back( wxVariant( wxString::FromUTF8( a.affects ) ) );
        m_list->AppendItem( row );
    }

    top->Add( m_list, 3, wxEXPAND | wxLEFT | wxRIGHT, 8 );

    if( m_actions.empty() )
    {
        auto* none = new wxStaticText( this, wxID_ANY, _( "Nothing to change: the system schematic "
                                                         "and the child boards agree." ) );
        top->Add( none, 0, wxALL, 8 );
    }

    top->Add( new wxStaticText( this, wxID_ANY, _( "Report" ) ), 0, wxLEFT | wxTOP, 8 );
    m_report = new wxTextCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition,
                               wxSize( -1, 110 ), wxTE_MULTILINE | wxTE_READONLY );
    top->Add( m_report, 1, wxEXPAND | wxALL, 8 );

    auto* buttons = new wxBoxSizer( wxHORIZONTAL );
    auto* all = new wxButton( this, wxID_ANY, _( "Select All" ) );
    auto* none = new wxButton( this, wxID_ANY, _( "Select None" ) );
    m_executeButton = new wxButton( this, wxID_ANY,
                                    wxString::Format( _( "Apply %zu Changes" ), m_actions.size() ) );
    m_executeButton->Enable( !m_actions.empty() );
    buttons->Add( all, 0, wxRIGHT, 6 );
    buttons->Add( none, 0 );
    buttons->AddStretchSpacer();
    buttons->Add( m_executeButton, 0, wxRIGHT, 6 );
    buttons->Add( new wxButton( this, wxID_CANCEL, _( "&Close" ) ), 0 );
    top->Add( buttons, 0, wxEXPAND | wxALL, 8 );
    SetSizer( top );

    all->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& ) { onSelectAll( true ); } );
    none->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& ) { onSelectAll( false ); } );
    m_executeButton->Bind( wxEVT_BUTTON, &DIALOG_MB_ECO::onExecute, this );

    if( !m_actions.empty() )
    {
        m_executeButton->SetDefault();
        SetInitialFocus( m_executeButton );
    }

    finishDialogSettings();
    SetSize( FromDIP( wxSize( 1400, 640 ) ) );
}


void DIALOG_MB_ECO::onSelectAll( bool aState )
{
    for( unsigned i = 0; i < m_list->GetItemCount(); ++i )
        m_list->SetToggleValue( aState, i, 0 );
}


void DIALOG_MB_ECO::onExecute( wxCommandEvent& )
{
    for( unsigned i = 0; i < m_actions.size(); ++i )
        m_actions[i].enabled = m_list->GetToggleValue( i, 0 );

    m_report->SetValue( m_execute( m_actions ) );
    m_executed = true;
    m_executeButton->Enable( false );

    // Leave the keyboard on Close so Return/Escape dismiss the finished change order.
    if( wxWindow* close = FindWindow( wxID_CANCEL ) )
        close->SetFocus();
}


// ---------------------------------------------------------------------------------------------
// Add connection
// ---------------------------------------------------------------------------------------------

DIALOG_MB_ADD_CONNECTION::DIALOG_MB_ADD_CONNECTION( wxWindow* aParent, const MB_SYSTEM& aSystem ) :
        DIALOG_SHIM( aParent, wxID_ANY, _( "Add Connection" ) ),
        m_system( aSystem )
{
    auto* grid = new wxFlexGridSizer( 2, 6, 8 );
    grid->AddGrowableCol( 1 );

    m_type = new wxChoice( this, wxID_ANY );

    for( MB_CONNECTION_TYPE t : { MB_CONNECTION_TYPE::DIRECT, MB_CONNECTION_TYPE::WIRE,
                                  MB_CONNECTION_TYPE::CABLE, MB_CONNECTION_TYPE::HARNESS } )
    {
        m_type->Append( wxString::FromUTF8( MbConnectionTypeLabel( t ) ) );
    }

    m_type->SetSelection( 0 );
    m_from = new wxChoice( this, wxID_ANY );
    m_to = new wxChoice( this, wxID_ANY );

    for( const MB_MODULE& m : m_system.modules )
    {
        for( const MB_ENTRY& e : m.entries )
        {
            m_entries.emplace_back( m.name, e.ref );
            const wxString label = wxString::Format( wxT( "%s %s  (%s, %d pins)" ),
                                                     wxString::FromUTF8( m.name ),
                                                     wxString::FromUTF8( e.ref ),
                                                     wxString::FromUTF8( e.value ), e.PinCount() );
            m_from->Append( label );
            m_to->Append( label );
        }
    }

    m_from->SetSelection( m_entries.empty() ? wxNOT_FOUND : 0 );
    m_to->SetSelection( m_entries.size() > 1 ? 1 : wxNOT_FOUND );
    m_harness = new wxTextCtrl( this, wxID_ANY );
    m_length = new wxTextCtrl( this, wxID_ANY, wxT( "0" ) );

    grid->Add( new wxStaticText( this, wxID_ANY, _( "Type:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_type, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "From:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_from, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "To:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_to, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "Cable / harness:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_harness, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "Length (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_length, 1, wxEXPAND );

    auto* top = new wxBoxSizer( wxVERTICAL );
    top->Add( grid, 1, wxEXPAND | wxALL, 12 );
    top->Add( CreateStdDialogButtonSizer( wxOK | wxCANCEL ), 0, wxEXPAND | wxALL, 8 );
    SetSizerAndFit( top );
    finishDialogSettings();
}


MB_CONNECTION DIALOG_MB_ADD_CONNECTION::Connection() const
{
    MB_CONNECTION c;
    c.uuid = MbNewUuid();
    c.type = static_cast<MB_CONNECTION_TYPE>( m_type->GetSelection() );

    if( m_from->GetSelection() >= 0 )
        std::tie( c.from_module, c.from_entry ) = m_entries[m_from->GetSelection()];

    if( m_to->GetSelection() >= 0 )
        std::tie( c.to_module, c.to_entry ) = m_entries[m_to->GetSelection()];

    c.harness = m_harness->GetValue().ToStdString();
    double length = 0;
    m_length->GetValue().ToDouble( &length );
    c.length_mm = length;
    return c;
}
