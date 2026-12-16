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

#include "dialog_mb_connection_manager.h"
#include "mb_sch_frame.h"

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/display.h>
#include <widgets/wx_grid.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/statbox.h>
#include <wx/stattext.h>

#include <algorithm>
#include <set>

namespace MULTIBOARD
{

namespace
{

wxSize ClampDialogToDisplay( wxWindow* aParent, wxSize aDesired )
{
    int idx = aParent ? wxDisplay::GetFromWindow( aParent ) : wxNOT_FOUND;
    if( idx == wxNOT_FOUND )
        idx = 0;

    if( wxDisplay::GetCount() > 0 )
    {
        const wxRect work = wxDisplay( idx ).GetClientArea();
        if( work.GetWidth() > 0 && work.GetHeight() > 0 )
        {
            const int maxW = std::max( 640, ( work.GetWidth() * 92 ) / 100 );
            const int maxH = std::max( 480, ( work.GetHeight() * 92 ) / 100 );
            aDesired.SetWidth( std::min( aDesired.GetWidth(), maxW ) );
            aDesired.SetHeight( std::min( aDesired.GetHeight(), maxH ) );
        }
    }

    return aDesired;
}

wxString FormatErcLabel( ERC_CODE aCode, const MB_PIN_MAPPING* aPm = nullptr )
{
    switch( aCode )
    {
    case ERC_CODE::OK:
        return _( "OK" );
    case ERC_CODE::PIN_COUNT_MISMATCH:
        return _( "Pin Count Mismatch" );
    case ERC_CODE::NET_NAME_CONFLICT:
        if( aPm
            && ( aPm->from_net.rfind( "Net-(", 0 ) == 0 || aPm->to_net.rfind( "Net-(", 0 ) == 0 ) )
            return _( "Auto-Net Candidate" );
        return _( "Net Conflict" );
    case ERC_CODE::POWER_GROUND_SHORT:
        return _( "Power-GND Short" );
    case ERC_CODE::UNCONNECTED_MATING_PIN:
        return _( "Unconnected Pin" );
    case ERC_CODE::STALE_CHILD_BOARD:
        return _( "Stale Child Board" );
    case ERC_CODE::REVERSED_PINOUT:
        return _( "Reversed Pinout" );
    }
    return wxString::FromUTF8( ErcCodeToString( aCode ) );
}

} // namespace

// ============================================================================
// DIALOG_MB_ECO_PREVIEW
// ============================================================================

DIALOG_MB_ECO_PREVIEW::DIALOG_MB_ECO_PREVIEW( wxWindow* aParent, ECO_DIRECTION aDirection,
                                              std::vector<MB_ECO_ACTION> aActions ) :
        DIALOG_SHIM( aParent, wxID_ANY,
                  aDirection == ECO_DIRECTION::IMPORT_FROM_CHILD
                          ? _( "Multi-Board ECO Preview — Import Changes from Child Boards" )
                          : _( "Multi-Board ECO Preview — Update Child Boards" ),
                  wxDefaultPosition, wxDefaultSize,
                  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_direction( aDirection ),
        m_actions( std::move( aActions ) )
{
    auto* root = new wxBoxSizer( wxVERTICAL );

    m_summary = new wxStaticText( this, wxID_ANY, wxEmptyString );
    root->Add( m_summary, 0, wxLEFT | wxTOP | wxRIGHT, 10 );

    m_grid = new WX_GRID( this, wxID_ANY );
    m_grid->CreateGrid( 0, 8 );
    m_grid->SetMinSize( FromDIP( wxSize( 600, 160 ) ) );
    m_grid->SetRowLabelSize( FromDIP( 36 ) );
    m_grid->SetDefaultRowSize( GetCharHeight() + FromDIP( 9 ) );
    m_grid->SetColFormatBool( 0 );
    m_grid->SetDefaultCellOverflow( false );

    const wxString cols[] = { _( "Apply" ), _( "ID" ), _( "Category" ), _( "Board Module" ),
                           _( "Target" ), _( "Before" ), _( "After" ), _( "Description" ) };
    for( int c = 0; c < 8; ++c )
        m_grid->SetColLabelValue( c, cols[c] );

    root->Add( m_grid, 1, wxEXPAND | wxALL, 10 );

    auto* btns = new wxBoxSizer( wxHORIZONTAL );
    auto* btnAll = new wxButton( this, wxID_ANY, _( "Select All" ) );
    auto* btnNone = new wxButton( this, wxID_ANY, _( "Select None" ) );
    auto* standard = CreateStdDialogButtonSizer( wxOK | wxCANCEL );

    btns->Add( btnAll, 0, wxRIGHT, 6 );
    btns->Add( btnNone, 0, wxRIGHT, 6 );
    btns->AddStretchSpacer( 1 );
    btns->Add( standard, 0 );
    root->Add( btns, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );

    btnAll->Bind( wxEVT_BUTTON, &DIALOG_MB_ECO_PREVIEW::OnSelectAll, this );
    btnNone->Bind( wxEVT_BUTTON, &DIALOG_MB_ECO_PREVIEW::OnSelectNone, this );

    PopulateGrid();
    SetSizer( root );
    SetupStandardButtons( { { wxID_OK, _( "Apply Selected Changes" ) } } );
    finishDialogSettings();
    const int rows = std::clamp( m_grid->GetNumberRows(), 5, 15 );
    const int height = FromDIP( 150 ) + rows * m_grid->GetDefaultRowSize();
    SetSize( ClampDialogToDisplay( aParent, wxSize( FromDIP( 1380 ), height ) ) );
}

void DIALOG_MB_ECO_PREVIEW::PopulateGrid()
{
    if( m_grid->GetNumberRows() > 0 )
        m_grid->DeleteRows( 0, m_grid->GetNumberRows() );
    if( !m_actions.empty() )
        m_grid->AppendRows( static_cast<int>( m_actions.size() ) );

    for( size_t i = 0; i < m_actions.size(); ++i )
    {
        const auto& a = m_actions[i];
        const int   r = static_cast<int>( i );
        m_grid->SetCellValue( r, 0, a.enabled ? "1" : "" );
        m_grid->SetCellValue( r, 1, wxString::FromUTF8( a.id ) );
        m_grid->SetCellValue( r, 2, wxString::FromUTF8( a.category ) );
        m_grid->SetCellValue( r, 3, wxString::FromUTF8( a.module_id ) );
        m_grid->SetCellValue( r, 4, wxString::FromUTF8( a.target ) );
        m_grid->SetCellValue( r, 5, wxString::FromUTF8( a.old_value ) );
        m_grid->SetCellValue( r, 6, wxString::FromUTF8( a.new_value ) );
        m_grid->SetCellValue( r, 7, wxString::FromUTF8( a.description ) );

        for( int c = 1; c < 8; ++c )
            m_grid->SetReadOnly( r, c, true );

        m_grid->SetCellFont( r, 6, GetFont().Bold() );
    }

    m_grid->AutoSizeColumns( false );
    for( int col = 0; col < m_grid->GetNumberCols(); ++col )
        m_grid->SetColSize( col, m_grid->GetColSize( col ) + FromDIP( 12 ) );

    m_grid->SetColSize( 0, FromDIP( 64 ) );
    m_grid->SetColSize( 7, std::max( FromDIP( 460 ), m_grid->GetColSize( 7 ) ) );
    m_summary->SetLabel( wxString::Format(
            m_direction == ECO_DIRECTION::IMPORT_FROM_CHILD
                    ? _( "Import from child boards (%zu changes)" )
                    : _( "Update child boards (%zu changes)" ), m_actions.size() ) );
}

void DIALOG_MB_ECO_PREVIEW::SyncCheckboxesFromGrid()
{
    for( size_t i = 0; i < m_actions.size() && static_cast<int>( i ) < m_grid->GetNumberRows(); ++i )
    {
        const wxString v = m_grid->GetCellValue( static_cast<int>( i ), 0 );
        m_actions[i].enabled = ( v == "1" || v == "true" || v == "yes" );
    }
}

void DIALOG_MB_ECO_PREVIEW::OnSelectAll( wxCommandEvent& )
{
    if( !m_grid->CommitPendingChanges() )
        return;

    for( int r = 0; r < m_grid->GetNumberRows(); ++r )
        m_grid->SetCellValue( r, 0, "1" );
}

void DIALOG_MB_ECO_PREVIEW::OnSelectNone( wxCommandEvent& )
{
    if( !m_grid->CommitPendingChanges() )
        return;

    for( int r = 0; r < m_grid->GetNumberRows(); ++r )
        m_grid->SetCellValue( r, 0, "" );
}

bool DIALOG_MB_ECO_PREVIEW::TransferDataFromWindow()
{
    if( !m_grid->CommitPendingChanges() )
        return false;

    SyncCheckboxesFromGrid();

    if( std::none_of( m_actions.begin(), m_actions.end(),
                      []( const MB_ECO_ACTION& aAction ) { return aAction.enabled; } ) )
    {
        wxMessageBox( _( "Select at least one change to apply." ), GetTitle(), wxOK | wxICON_INFORMATION, this );
        return false;
    }

    return DIALOG_SHIM::TransferDataFromWindow();
}

// ============================================================================
// DIALOG_MB_CONNECTION_MANAGER
// ============================================================================

DIALOG_MB_CONNECTION_MANAGER::DIALOG_MB_CONNECTION_MANAGER( MB_SCH_FRAME* aParent ) :
        DIALOG_SHIM( aParent, wxID_ANY, _( "Multi-Board Connection Manager" ), wxDefaultPosition,
                  wxDefaultSize,
                  wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_frame( aParent ),
        m_schematic( aParent->Schematic() )
{
    auto* root = new wxBoxSizer( wxVERTICAL );

    auto* summary = new wxBoxSizer( wxHORIZONTAL );
    m_statsLabel = new wxStaticText( this, wxID_ANY, wxEmptyString );
    m_ercBadge = new wxStaticText( this, wxID_ANY, wxEmptyString );
    m_ercBadge->SetFont( GetFont().Bold() );
    summary->Add( m_statsLabel, 1, wxALIGN_CENTER_VERTICAL );
    summary->Add( m_ercBadge, 0, wxALIGN_CENTER_VERTICAL );
    root->Add( summary, 0, wxEXPAND | wxLEFT | wxTOP | wxRIGHT, 10 );

    // Action & filter bar
    auto* ctrlBar = new wxBoxSizer( wxHORIZONTAL );
    ctrlBar->Add( new wxStaticText( this, wxID_ANY, _( "Filter:" ) ), 0,
                  wxALIGN_CENTER_VERTICAL | wxRIGHT, 6 );

    m_filterChoice = new wxChoice( this, wxID_ANY );
    m_filterChoice->Append( _( "All Connections" ) );
    m_filterChoice->Append( _( "Conflicts and Errors" ) );
    for( const auto& c : m_schematic.connections )
        m_filterChoice->Append( wxString::FromUTF8( c.id + " (" + c.label + ")" ) );
    m_filterChoice->SetSelection( 0 );
    m_filterChoice->SetMinSize( FromDIP( wxSize( 230, -1 ) ) );
    ctrlBar->Add( m_filterChoice, 1, wxRIGHT, 12 );

    auto* btnSwap = new wxButton( this, wxID_ANY, _( "Swap Pins" ) );
    auto* btnRev = new wxButton( this, wxID_ANY, _( "Reverse Pinout" ) );
    auto* btnErc = new wxButton( this, wxID_ANY, _( "Run ERC" ) );
    auto* btnImp = new wxButton( this, wxID_ANY, _( "Import Changes..." ) );
    auto* btnPush = new wxButton( this, wxID_ANY, _( "Update Child Boards..." ) );

    ctrlBar->Add( btnSwap, 0, wxRIGHT, 6 );
    ctrlBar->Add( btnRev, 0, wxRIGHT, 6 );
    ctrlBar->Add( btnErc, 0 );

    root->Add( ctrlBar, 0, wxEXPAND | wxALL, 8 );

    // Main pin-to-pin connection grid
    m_grid = new WX_GRID( this, wxID_ANY );
    m_grid->CreateGrid( 0, 13 );
    m_grid->SetMinSize( FromDIP( wxSize( 640, 180 ) ) );
    m_grid->SetRowLabelSize( FromDIP( 38 ) );
    m_grid->SetDefaultRowSize( GetCharHeight() + FromDIP( 9 ) );
    m_grid->SetSelectionMode( wxGrid::wxGridSelectRows );
    m_grid->SetDefaultCellOverflow( false );

    const wxString headers[] = { _( "Connection" ), _( "Type" ), _( "From Board" ),
                                 _( "From Conn" ), _( "From Pin" ), _( "From Net" ), "↔",
                                 _( "To Board" ), _( "To Conn" ), _( "To Pin" ),
                                 _( "To Net" ), _( "System Net" ), _( "Status" ) };

    for( int c = 0; c < 13; ++c )
        m_grid->SetColLabelValue( c, headers[c] );

    root->Add( m_grid, 5, wxEXPAND | wxLEFT | wxRIGHT, 8 );

    // Cross-Board ERC violations panel
    auto* ercBox = new wxStaticBoxSizer( wxVERTICAL, this, _( "Cross-Board ERC" ) );
    m_ercList = new wxListCtrl( this, wxID_ANY, wxDefaultPosition, wxSize( -1, 215 ),
                                wxLC_REPORT | wxLC_SINGLE_SEL | wxLC_HRULES );
    m_ercList->SetMinSize( FromDIP( wxSize( 480, 110 ) ) );
    m_ercList->InsertColumn( 0, _( "Severity" ), wxLIST_FORMAT_LEFT, 82 );
    m_ercList->InsertColumn( 1, _( "Rule" ), wxLIST_FORMAT_LEFT, 165 );
    m_ercList->InsertColumn( 2, _( "Connection" ), wxLIST_FORMAT_LEFT, 96 );
    m_ercList->InsertColumn( 3, _( "Message" ), wxLIST_FORMAT_LEFT, 960 );
    ercBox->Add( m_ercList, 1, wxEXPAND | wxALL, 4 );
    root->Add( ercBox, 2, wxEXPAND | wxALL, 8 );

    // Bottom close bar
    auto* footer = new wxBoxSizer( wxHORIZONTAL );
    auto* hint = new wxStaticText(
            this, wxID_ANY,
            _( "Edit To Pin or System Net, or select two rows to swap pins." ) );
    footer->Add( btnImp, 0, wxRIGHT, 6 );
    footer->Add( btnPush, 0, wxRIGHT, 12 );
    footer->Add( hint, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 4 );
    auto* btnClose = new wxButton( this, wxID_OK, _( "Close" ) );
    footer->Add( btnClose, 0 );
    root->Add( footer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8 );

    m_filterChoice->Bind( wxEVT_CHOICE, &DIALOG_MB_CONNECTION_MANAGER::OnFilterChanged, this );
    m_grid->Bind( wxEVT_GRID_CELL_CHANGING, &DIALOG_MB_CONNECTION_MANAGER::OnCellChanging, this );
    m_grid->Bind( wxEVT_GRID_CELL_CHANGED, &DIALOG_MB_CONNECTION_MANAGER::OnCellChanged, this );
    btnSwap->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::OnSwapPins, this );
    btnRev->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::OnReversePinout, this );
    btnErc->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::OnRunErc, this );
    btnImp->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::OnImportEco, this );
    btnPush->Bind( wxEVT_BUTTON, &DIALOG_MB_CONNECTION_MANAGER::OnPushEco, this );
    m_ercList->Bind( wxEVT_LIST_ITEM_SELECTED, &DIALOG_MB_CONNECTION_MANAGER::OnViolationSelected,
                     this );

    SetSizer( root );
    RefreshErc();
    finishDialogSettings();
    SetSize( ClampDialogToDisplay( aParent, FromDIP( wxSize( 1420, 900 ) ) ) );
}

void DIALOG_MB_CONNECTION_MANAGER::RefreshErc()
{
    // The dock and the dialog must display the same ERC snapshot during edits.
    m_frame->RefreshAll();
    RebuildTable();

    int errCount = 0;
    int warnCount = 0;
    m_ercList->DeleteAllItems();
    for( size_t i = 0; i < m_frame->Violations().size(); ++i )
    {
        const auto& v = m_frame->Violations()[i];
        if( v.severity == ERC_SEVERITY::ERR )
            ++errCount;
        else if( v.severity == ERC_SEVERITY::WARNING )
            ++warnCount;

        long idx = m_ercList->InsertItem( static_cast<long>( i ),
                                          wxString::FromUTF8( ErcSeverityToString( v.severity ) ).Upper() );
        m_ercList->SetItem( idx, 1, FormatErcLabel( v.code ) );
        m_ercList->SetItem( idx, 2, wxString::FromUTF8( v.connection_id ) );
        m_ercList->SetItem( idx, 3, wxString::FromUTF8( v.message ) );
        if( v.severity == ERC_SEVERITY::ERR )
            m_ercList->SetItemFont( idx, GetFont().Bold() );
    }

    size_t totalPins = 0;
    for( const auto& c : m_schematic.connections )
        totalPins += c.pin_mappings.size();

    m_statsLabel->SetLabel( wxString::Format( _( "%zu modules  |  %zu connections  |  %zu mapped pins" ),
                                              m_schematic.modules.size(),
                                              m_schematic.connections.size(), totalPins ) );

    m_ercBadge->SetLabel( wxString::Format( _( "ERC: %d errors, %d warnings" ), errCount, warnCount ) );
    m_ercList->SetColumnWidth( 3, wxLIST_AUTOSIZE );
    m_ercList->SetColumnWidth( 3, std::max( FromDIP( 620 ), m_ercList->GetColumnWidth( 3 ) ) );
    Layout();
}

void DIALOG_MB_CONNECTION_MANAGER::RebuildTable()
{
    if( m_grid->GetNumberRows() > 0 )
        m_grid->DeleteRows( 0, m_grid->GetNumberRows() );
    m_visibleRows.clear();

    const int filterSel = m_filterChoice->GetSelection();

    for( size_t ci = 0; ci < m_schematic.connections.size(); ++ci )
    {
        if( filterSel >= 2 && static_cast<size_t>( filterSel - 2 ) != ci )
            continue;

        const auto& conn = m_schematic.connections[ci];
        for( size_t mi = 0; mi < conn.pin_mappings.size(); ++mi )
        {
            const auto& pm = conn.pin_mappings[mi];
            if( filterSel == 1 && pm.status == ERC_CODE::OK )
                continue;

            m_visibleRows.push_back( { ci, mi } );
        }
    }

    if( !m_visibleRows.empty() )
        m_grid->AppendRows( static_cast<int>( m_visibleRows.size() ) );

    for( size_t r = 0; r < m_visibleRows.size(); ++r )
    {
        const auto& ref = m_visibleRows[r];
        const auto& conn = m_schematic.connections[ref.conn_idx];
        const auto& pm = conn.pin_mappings[ref.map_idx];
        const int   row = static_cast<int>( r );

        m_grid->SetCellValue( row, 0, wxString::FromUTF8( conn.id ) );
        m_grid->SetCellValue( row, 1, wxString::FromUTF8( ConnTypeToString( conn.type ) ).Upper() );
        m_grid->SetCellValue( row, 2, wxString::FromUTF8( conn.from_module ) );
        m_grid->SetCellValue( row, 3, wxString::FromUTF8( conn.from_entry ) );
        m_grid->SetCellValue( row, 4, wxString::FromUTF8( pm.from_pin ) );
        m_grid->SetCellValue( row, 5, wxString::FromUTF8( pm.from_net ) );
        m_grid->SetCellValue( row, 6, pm.swapped ? "⇄" : "↔" );
        m_grid->SetCellAlignment( row, 6, wxALIGN_CENTRE, wxALIGN_CENTRE );
        m_grid->SetCellValue( row, 7, wxString::FromUTF8( conn.to_module ) );
        m_grid->SetCellValue( row, 8, wxString::FromUTF8( conn.to_entry ) );
        m_grid->SetCellValue( row, 9, wxString::FromUTF8( pm.to_pin ) );
        m_grid->SetCellValue( row, 10, wxString::FromUTF8( pm.to_net ) );
        m_grid->SetCellValue( row, 11, wxString::FromUTF8( pm.system_net ) );
        m_grid->SetCellValue( row, 12, FormatErcLabel( pm.status, &pm ) );

        for( int c = 0; c < 13; ++c )
            m_grid->SetReadOnly( row, c, ( c != 9 && c != 11 ) );

        m_grid->SetCellFont( row, 9, GetFont().Bold() );
        m_grid->SetCellFont( row, 11, GetFont().Bold() );

        if( pm.status != ERC_CODE::OK )
            m_grid->SetCellFont( row, 12, GetFont().Bold() );
    }

    m_grid->AutoSizeColumns( false );

    for( int col = 0; col < m_grid->GetNumberCols(); ++col )
        m_grid->SetColSize( col, m_grid->GetColSize( col ) + FromDIP( 10 ) );
}


bool DIALOG_MB_CONNECTION_MANAGER::TransferDataFromWindow()
{
    return m_grid->CommitPendingChanges() && DIALOG_SHIM::TransferDataFromWindow();
}


void DIALOG_MB_CONNECTION_MANAGER::OnCellChanging( wxGridEvent& aEvent )
{
    if( aEvent.GetCol() != 9 || static_cast<size_t>( aEvent.GetRow() ) >= m_visibleRows.size() )
        return;

    const auto& conn = m_schematic.connections[m_visibleRows[aEvent.GetRow()].conn_idx];
    const auto* mod = m_schematic.FindModule( conn.to_module );
    const auto* entry = mod ? mod->FindEntry( conn.to_entry ) : nullptr;

    if( !entry || !entry->FindPin( aEvent.GetString().ToStdString() ) )
    {
        aEvent.Veto();
        wxMessageBox( _( "Enter a pin number on the destination connector." ), GetTitle(),
                      wxOK | wxICON_WARNING, this );
    }
}


void DIALOG_MB_CONNECTION_MANAGER::OnFilterChanged( wxCommandEvent& )
{
    RebuildTable();
}

void DIALOG_MB_CONNECTION_MANAGER::OnCellChanged( wxGridEvent& aEvent )
{
    const int row = aEvent.GetRow();
    const int col = aEvent.GetCol();
    if( row < 0 || static_cast<size_t>( row ) >= m_visibleRows.size() )
        return;

    const auto& ref = m_visibleRows[row];
    auto&       conn = m_schematic.connections[ref.conn_idx];
    auto&       pm = conn.pin_mappings[ref.map_idx];
    const std::string val = m_grid->GetCellValue( row, col ).ToStdString();

    if( col == 9 ) // To Pin edited
    {
        pm.to_pin = val;
        pm.swapped = true;
        pm.to_net.clear();
        if( const auto* mod = m_schematic.FindModule( conn.to_module ) )
        {
            if( const auto* entry = mod->FindEntry( conn.to_entry ) )
            {
                if( const auto* pin = entry->FindPin( val ) )
                    pm.to_net = pin->net_name;
            }
        }
        m_modified = true;
        CallAfter( [this]() { RefreshErc(); } );
    }
    else if( col == 11 ) // System Net edited
    {
        pm.system_net = val;
        m_modified = true;
        CallAfter( [this]() { RefreshErc(); } );
    }
}

void DIALOG_MB_CONNECTION_MANAGER::OnSwapPins( wxCommandEvent& )
{
    std::set<int> selectedRows;
    for( int r : m_grid->GetSelectedRows() )
        selectedRows.insert( r );

    const wxGridCellCoordsArray blockTL = m_grid->GetSelectionBlockTopLeft();
    const wxGridCellCoordsArray blockBR = m_grid->GetSelectionBlockBottomRight();
    for( size_t i = 0; i < blockTL.size() && i < blockBR.size(); ++i )
    {
        for( int r = blockTL[i].GetRow(); r <= blockBR[i].GetRow(); ++r )
            selectedRows.insert( r );
    }
    const wxGridCellCoordsArray selectedCells = m_grid->GetSelectedCells();
    for( size_t i = 0; i < selectedCells.size(); ++i )
        selectedRows.insert( selectedCells[i].GetRow() );

    if( selectedRows.size() != 2 )
    {
        wxMessageBox( _( "Select exactly two rows in the same connection to swap their target pins." ),
                      _( "Swap Pins" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    auto it = selectedRows.begin();
    const int rowA = *it++;
    const int rowB = *it;
    if( rowA < 0 || rowB < 0 || static_cast<size_t>( rowA ) >= m_visibleRows.size()
        || static_cast<size_t>( rowB ) >= m_visibleRows.size() )
    {
        return;
    }

    const auto& a = m_visibleRows[rowA];
    const auto& b = m_visibleRows[rowB];
    if( a.conn_idx != b.conn_idx )
    {
        wxMessageBox( _( "Both selected rows must belong to the same connection." ),
                      _( "Swap Pins" ), wxOK | wxICON_WARNING, this );
        return;
    }

    if( SwapConnectionPins( m_schematic, m_schematic.connections[a.conn_idx].id, a.map_idx,
                            b.map_idx ) )
    {
        m_modified = true;
        RefreshErc();
    }
}

void DIALOG_MB_CONNECTION_MANAGER::OnReversePinout( wxCommandEvent& )
{
    std::string connId;
    int row = m_grid->GetGridCursorRow();
    if( row >= 0 && static_cast<size_t>( row ) < m_visibleRows.size() )
    {
        connId = m_schematic.connections[m_visibleRows[row].conn_idx].id;
    }
    else if( m_filterChoice && m_filterChoice->GetSelection() >= 2 )
    {
        const size_t idx = static_cast<size_t>( m_filterChoice->GetSelection() - 2 );
        if( idx < m_schematic.connections.size() )
            connId = m_schematic.connections[idx].id;
    }
    else if( !m_visibleRows.empty() )
    {
        wxArrayInt sel = m_grid->GetSelectedRows();
        if( !sel.empty() && sel[0] >= 0 && static_cast<size_t>( sel[0] ) < m_visibleRows.size() )
            connId = m_schematic.connections[m_visibleRows[sel[0]].conn_idx].id;
    }

    if( connId.empty() )
    {
        wxMessageBox( _( "Select a row or filter to a connection to reverse its pinout." ),
                      _( "Reverse Pinout" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    if( ReverseConnectionPinout( m_schematic, connId ) )
    {
        m_modified = true;
        RefreshErc();
    }
}

void DIALOG_MB_CONNECTION_MANAGER::OnRunErc( wxCommandEvent& )
{
    RefreshErc();
}

void DIALOG_MB_CONNECTION_MANAGER::ShowEcoPreview( ECO_DIRECTION aDirection )
{
    if( !m_grid->CommitPendingChanges() )
        return;

    std::vector<MB_ECO_ACTION> actions = ( aDirection == ECO_DIRECTION::IMPORT_FROM_CHILD )
                                                 ? ComputeImportEco( m_schematic )
                                                 : ComputePushEco( m_schematic );

    if( actions.empty() )
    {
        wxMessageBox( _( "No pending ECO differences found; child boards and multi-board schematic are in sync." ),
                      _( "Multi-Board ECO" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    DIALOG_MB_ECO_PREVIEW dlg( IsShown() ? this : GetParent(), aDirection, std::move( actions ) );
    if( dlg.ShowModal() == wxID_OK )
    {
        const MB_ECO_RESULT res = ApplyEcoActions( m_schematic, dlg.GetActions() );
        if( res.applied_count > 0 )
            m_modified = true;
        RefreshErc();

        if( !res.errors.empty() )
        {
            wxString msg = wxString::Format( _( "Applied %d ECO change(s), with %zu error(s):\n\n" ),
                                             res.applied_count, res.errors.size() );
            for( const std::string& err : res.errors )
                msg += wxS( "• " ) + wxString::FromUTF8( err ) + wxS( "\n" );
            wxMessageBox( msg, _( "Multi-Board ECO Warnings" ), wxOK | wxICON_WARNING, this );
        }
    }
}

void DIALOG_MB_CONNECTION_MANAGER::OnImportEco( wxCommandEvent& )
{
    ShowEcoPreview( ECO_DIRECTION::IMPORT_FROM_CHILD );
}

void DIALOG_MB_CONNECTION_MANAGER::OnPushEco( wxCommandEvent& )
{
    ShowEcoPreview( ECO_DIRECTION::UPDATE_CHILD_BOARD );
}

void DIALOG_MB_CONNECTION_MANAGER::OnViolationSelected( wxListEvent& aEvent )
{
    const long idx = aEvent.GetIndex();
    if( idx < 0 || static_cast<size_t>( idx ) >= m_frame->Violations().size() )
        return;

    const auto& v = m_frame->Violations()[idx];

    if( m_filterChoice->GetSelection() != 0 )
    {
        m_filterChoice->SetSelection( 0 );
        RebuildTable();
    }

    for( size_t r = 0; r < m_visibleRows.size(); ++r )
    {
        const auto& ref = m_visibleRows[r];
        const auto& conn = m_schematic.connections[ref.conn_idx];
        const auto& pm = conn.pin_mappings[ref.map_idx];
        if( conn.id == v.connection_id
            && ( v.from_pin.empty() || pm.from_pin == v.from_pin )
            && ( v.to_pin.empty() || pm.to_pin == v.to_pin ) )
        {
            m_grid->SetGridCursor( static_cast<int>( r ), 0 );
            m_grid->SelectRow( static_cast<int>( r ), false );
            m_grid->MakeCellVisible( static_cast<int>( r ), 0 );
            break;
        }
    }
}

} // namespace MULTIBOARD
