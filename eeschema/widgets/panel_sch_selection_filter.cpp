/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2024 Jon Evans <jon@craftyjon.com>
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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <project/sch_project_settings.h>
#include <sch_base_frame.h>
#include <tool/tool_manager.h>
#include <tools/sch_selection_tool.h>
#include <widgets/panel_sch_selection_filter.h>
#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace
{
enum SCH_FILTER_PRESET
{
    SCH_PRESET_ALL = 0,
    SCH_PRESET_WIRES,
    SCH_PRESET_SYMBOLS,
    SCH_PRESET_NONE
};

enum SCH_FILTER_CTX_ID
{
    SCH_CTX_ONLY = wxID_HIGHEST + 70,
    SCH_CTX_INVERT,
    SCH_CTX_RESET_ALL
};
} // namespace


wxDEFINE_EVENT( EVT_SCH_SELECTION_FILTER_FLASH, SCH_SELECTION_FILTER_EVENT );

PANEL_SCH_SELECTION_FILTER::PANEL_SCH_SELECTION_FILTER( wxWindow* aParent ) :
        PANEL_SCH_SELECTION_FILTER_BASE( aParent ),
        m_frame( dynamic_cast<SCH_BASE_FRAME*>( aParent ) ),
        m_onlyCheckbox( nullptr ),
        m_btnPresetAll( nullptr ),
        m_btnPresetWires( nullptr ),
        m_btnPresetSymbols( nullptr ),
        m_btnPresetNone( nullptr ),
        m_statusBadge( nullptr )
{
    wxFont font = KIUI::GetInfoFont( this );
    m_cbLockedItems->SetFont( font );
    m_cbSymbols->SetFont( font );
    m_cbText->SetFont( font );
    m_cbWires->SetFont( font );
    m_cbLabels->SetFont( font );
    m_cbPins->SetFont( font );
    m_cbGraphics->SetFont( font );
    m_cbImages->SetFont( font );
    m_cbOtherItems->SetFont( font );
    m_cbAllItems->SetFont( font );
    m_cbRuleAreas->SetFont( font );

    SetBorders( true, false, false, false );

    wxASSERT( m_frame );
    m_tool = m_frame->GetToolManager()->GetTool<SCH_SELECTION_TOOL>();
    wxASSERT( m_tool );

    const bool isSymEdit = ( m_frame->GetFrameType() == FRAME_SCH_SYMBOL_EDITOR );

    if( wxSizer* baseSizer = GetSizer() )
    {
        SetSizer( nullptr, false );

        wxBoxSizer* outerSizer = new wxBoxSizer( wxVERTICAL );
        wxBoxSizer* presetSizer = new wxBoxSizer( wxHORIZONTAL );

        auto makePresetBtn =
                [&]( const wxString& aLabel, const wxString& aTip, int aPresetId ) -> wxButton*
                {
                    wxButton* btn = new wxButton( this, wxID_ANY, aLabel, wxDefaultPosition,
                                                  wxDefaultSize, wxBU_EXACTFIT );
                    btn->SetFont( font );
                    btn->SetToolTip( aTip );
                    btn->Bind( wxEVT_BUTTON,
                               [this, aPresetId]( wxCommandEvent& )
                               {
                                   applyPreset( aPresetId );
                               } );
                    presetSizer->Add( btn, 0, wxALIGN_CENTER_VERTICAL | wxRIGHT, FromDIP( 2 ) );
                    return btn;
                };

        m_btnPresetAll = makePresetBtn( _( "All" ), _( "Select all item types" ), SCH_PRESET_ALL );

        if( isSymEdit )
        {
            m_btnPresetWires = makePresetBtn( _( "Pins" ), _( "Pins only" ), SCH_PRESET_WIRES );
        }
        else
        {
            m_btnPresetWires   = makePresetBtn( _( "Wires" ), _( "Wires, labels, and pins only" ), SCH_PRESET_WIRES );
            m_btnPresetSymbols = makePresetBtn( _( "Symbols" ), _( "Symbols and text only" ), SCH_PRESET_SYMBOLS );
        }

        m_btnPresetNone = makePresetBtn( _( "None" ), _( "Clear all item types" ), SCH_PRESET_NONE );

        presetSizer->AddStretchSpacer( 1 );

        m_statusBadge = new wxStaticText( this, wxID_ANY, wxEmptyString );
        m_statusBadge->SetFont( font );
        presetSizer->Add( m_statusBadge, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP( 4 ) );

        outerSizer->Add( presetSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP( 4 ) );
        outerSizer->Add( baseSizer, 1, wxEXPAND );

        SetSizer( outerSizer );
        Layout();
    }

    if( isSymEdit )
    {
        Freeze();
        m_gridSizer->SetItemPosition( m_cbSymbols, wxGBPosition( 6, 0 ) );
        m_gridSizer->SetItemPosition( m_cbWires, wxGBPosition( 6, 1 ) );
        m_gridSizer->SetItemPosition( m_cbLabels, wxGBPosition( 7, 0 ) );
        m_gridSizer->SetItemPosition( m_cbImages, wxGBPosition( 7, 1 ) );
        m_cbSymbols->Hide();
        m_cbWires->Hide();
        m_cbLabels->Hide();
        m_cbImages->Hide();
        m_cbRuleAreas->Hide();

        m_gridSizer->SetItemPosition( m_cbPins, wxGBPosition( 1, 0 ) );
        m_gridSizer->SetItemPosition( m_cbText, wxGBPosition( 1, 1 ) );
        m_gridSizer->SetItemPosition( m_cbGraphics, wxGBPosition( 2, 0 ) );
        m_gridSizer->SetItemPosition( m_cbOtherItems, wxGBPosition( 2, 1 ) );
        Thaw();
    }

    for( wxCheckBox* cb : itemCheckboxes() )
    {
        cb->SetToolTip( _( "Right-click or Alt+click to solo (Alt+click again to restore)" ) );
        cb->Bind( wxEVT_RIGHT_DOWN, &PANEL_SCH_SELECTION_FILTER::onRightClick, this );
        cb->Bind( wxEVT_LEFT_DOWN, &PANEL_SCH_SELECTION_FILTER::onCheckboxLeftDown, this );
        cb->Bind( wxEVT_LEFT_DCLICK, &PANEL_SCH_SELECTION_FILTER::onCheckboxDClick, this );
    }

    SCH_SELECTION_FILTER_OPTIONS& opts = m_tool->GetFilter();
    SetCheckboxesFromFilter( opts );

    m_frame->Bind( EDA_LANG_CHANGED, &PANEL_SCH_SELECTION_FILTER::OnLanguageChanged, this );

    m_flashSteps = 10;
    m_flashTimer.SetOwner( this );
    Bind( wxEVT_TIMER, &PANEL_SCH_SELECTION_FILTER::onFlashTimer, this );
    aParent->Bind( EVT_SCH_SELECTION_FILTER_FLASH, &PANEL_SCH_SELECTION_FILTER::OnFlashEvent, this );
}


PANEL_SCH_SELECTION_FILTER::~PANEL_SCH_SELECTION_FILTER()
{
    // Stop any active flashing
    m_flashTimer.Stop();

#ifndef __WXMSW__
    if( !m_flashCounters.empty() )
    {
        Unbind( wxEVT_PAINT, &PANEL_SCH_SELECTION_FILTER::onPanelPaint, this );
    }
#endif

    m_flashCounters.clear();

    m_frame->Unbind( EDA_LANG_CHANGED, &PANEL_SCH_SELECTION_FILTER::OnLanguageChanged, this );
    m_frame->Unbind( EVT_SCH_SELECTION_FILTER_FLASH, &PANEL_SCH_SELECTION_FILTER::OnFlashEvent, this );
}


void PANEL_SCH_SELECTION_FILTER::SetCheckboxesFromFilter( SCH_SELECTION_FILTER_OPTIONS& aOptions )
{
    Freeze();

    m_cbLockedItems->SetValue( aOptions.lockedItems );
    m_cbSymbols->SetValue( aOptions.symbols );
    m_cbText->SetValue( aOptions.text );
    m_cbWires->SetValue( aOptions.wires );
    m_cbLabels->SetValue( aOptions.labels );
    m_cbPins->SetValue( aOptions.pins );
    m_cbGraphics->SetValue( aOptions.graphics );
    m_cbImages->SetValue( aOptions.images );
    m_cbRuleAreas->SetValue( aOptions.ruleAreas );
    m_cbOtherItems->SetValue( aOptions.otherItems );

    m_cbAllItems->SetValue( aOptions.All() );
    updatePresetBarState();

    Thaw();
}


void PANEL_SCH_SELECTION_FILTER::OnFilterChanged( wxCommandEvent& aEvent )
{
    if( aEvent.GetEventObject() == m_cbAllItems )
    {
        bool newState = m_cbAllItems->GetValue();

        m_cbSymbols->SetValue( newState );
        m_cbText->SetValue( newState );
        m_cbWires->SetValue( newState );
        m_cbLabels->SetValue( newState );
        m_cbPins->SetValue( newState );
        m_cbGraphics->SetValue( newState );
        m_cbImages->SetValue( newState );
        m_cbRuleAreas->SetValue( newState );
        m_cbOtherItems->SetValue( newState );
    }

    SCH_SELECTION_FILTER_OPTIONS& opts = m_tool->GetFilter();

    // If any of the other checkboxes turned off, turn off the All Items checkbox
    bool allChecked = setFilterFromCheckboxes( opts );
    m_cbAllItems->SetValue( allChecked );
    updatePresetBarState();
}


bool PANEL_SCH_SELECTION_FILTER::setFilterFromCheckboxes( SCH_SELECTION_FILTER_OPTIONS& aOptions )
{
    aOptions.lockedItems = m_cbLockedItems->GetValue();
    aOptions.symbols     = m_cbSymbols->GetValue();
    aOptions.text        = m_cbText->GetValue();
    aOptions.wires       = m_cbWires->GetValue();
    aOptions.labels      = m_cbLabels->GetValue();
    aOptions.pins        = m_cbPins->GetValue();
    aOptions.graphics    = m_cbGraphics->GetValue();
    aOptions.images      = m_cbImages->GetValue();
    aOptions.ruleAreas   = m_cbRuleAreas->GetValue();
    aOptions.otherItems  = m_cbOtherItems->GetValue();

    return aOptions.All();
}


void PANEL_SCH_SELECTION_FILTER::onRightClick( wxMouseEvent& aEvent )
{
    wxMenu menu;

    wxCheckBox* cb = dynamic_cast<wxCheckBox*>( aEvent.GetEventObject() );

    if( !cb )
        return;

    m_onlyCheckbox = cb;

    wxString label;
    label.Printf( _( "Only %s" ), cb->GetLabel().Lower() );

    menu.Append( new wxMenuItem( &menu, SCH_CTX_ONLY, label, wxEmptyString, wxITEM_NORMAL ) );
    menu.AppendSeparator();
    menu.Append( new wxMenuItem( &menu, SCH_CTX_INVERT, _( "Invert Filter" ), wxEmptyString, wxITEM_NORMAL ) );
    menu.Append( new wxMenuItem( &menu, SCH_CTX_RESET_ALL, _( "Reset All" ), wxEmptyString, wxITEM_NORMAL ) );

    menu.Bind( wxEVT_COMMAND_MENU_SELECTED, &PANEL_SCH_SELECTION_FILTER::onPopupSelection, this );

    PopupMenu( &menu );
}


void PANEL_SCH_SELECTION_FILTER::onCheckboxLeftDown( wxMouseEvent& aEvent )
{
    if( aEvent.AltDown() )
    {
        if( wxCheckBox* cb = dynamic_cast<wxCheckBox*>( aEvent.GetEventObject() ) )
        {
            soloCheckbox( cb );
            return;
        }
    }

    aEvent.Skip();
}


void PANEL_SCH_SELECTION_FILTER::onCheckboxDClick( wxMouseEvent& aEvent )
{
    if( wxCheckBox* cb = dynamic_cast<wxCheckBox*>( aEvent.GetEventObject() ) )
    {
        soloCheckbox( cb );
        return;
    }

    aEvent.Skip();
}


void PANEL_SCH_SELECTION_FILTER::onPopupSelection( wxCommandEvent& aEvent )
{
    switch( aEvent.GetId() )
    {
    case SCH_CTX_ONLY:
        if( m_onlyCheckbox )
            soloCheckbox( m_onlyCheckbox );
        break;

    case SCH_CTX_INVERT:
        invertFilter();
        break;

    case SCH_CTX_RESET_ALL:
        applyPreset( SCH_PRESET_ALL );
        break;

    default:
        break;
    }

    m_onlyCheckbox = nullptr;
}


std::vector<wxCheckBox*> PANEL_SCH_SELECTION_FILTER::itemCheckboxes() const
{
    if( m_frame && m_frame->GetFrameType() == FRAME_SCH_SYMBOL_EDITOR )
        return { m_cbPins, m_cbText, m_cbGraphics, m_cbOtherItems };

    return { m_cbSymbols,  m_cbText,   m_cbWires,     m_cbLabels,    m_cbPins,
             m_cbGraphics, m_cbImages, m_cbRuleAreas, m_cbOtherItems };
}


void PANEL_SCH_SELECTION_FILTER::soloCheckbox( wxCheckBox* aBox )
{
    if( !aBox )
        return;

    const auto boxes = itemCheckboxes();
    bool       alreadySolo = aBox->GetValue();

    if( alreadySolo )
    {
        for( wxCheckBox* cb : boxes )
        {
            if( cb != aBox && cb->GetValue() )
            {
                alreadySolo = false;
                break;
            }
        }
    }

    Freeze();

    if( alreadySolo && !m_preSoloSnapshot.empty() )
    {
        for( wxCheckBox* cb : boxes )
        {
            if( auto it = m_preSoloSnapshot.find( cb ); it != m_preSoloSnapshot.end() )
                cb->SetValue( it->second );
        }

        m_preSoloSnapshot.clear();
    }
    else
    {
        m_preSoloSnapshot.clear();

        for( wxCheckBox* cb : boxes )
        {
            m_preSoloSnapshot[cb] = cb->GetValue();
            cb->SetValue( cb == aBox );
        }
    }

    Thaw();

    wxCommandEvent dummy;
    OnFilterChanged( dummy );
}


void PANEL_SCH_SELECTION_FILTER::invertFilter()
{
    m_preSoloSnapshot.clear();

    Freeze();

    for( wxCheckBox* cb : itemCheckboxes() )
        cb->SetValue( !cb->GetValue() );

    Thaw();

    wxCommandEvent dummy;
    OnFilterChanged( dummy );
}


void PANEL_SCH_SELECTION_FILTER::applyPreset( int aPresetId )
{
    m_preSoloSnapshot.clear();

    const bool isSymEdit = ( m_frame && m_frame->GetFrameType() == FRAME_SCH_SYMBOL_EDITOR );

    Freeze();

    for( wxCheckBox* cb : itemCheckboxes() )
        cb->SetValue( aPresetId == SCH_PRESET_ALL );

    switch( aPresetId )
    {
    case SCH_PRESET_WIRES:
        if( isSymEdit )
        {
            m_cbPins->SetValue( true );
        }
        else
        {
            m_cbWires->SetValue( true );
            m_cbLabels->SetValue( true );
            m_cbPins->SetValue( true );
        }
        break;

    case SCH_PRESET_SYMBOLS:
        m_cbSymbols->SetValue( true );
        m_cbText->SetValue( true );
        break;

    case SCH_PRESET_ALL:
    case SCH_PRESET_NONE:
    default:
        break;
    }

    Thaw();

    wxCommandEvent dummy;
    OnFilterChanged( dummy );
}


void PANEL_SCH_SELECTION_FILTER::updatePresetBarState()
{
    if( !m_statusBadge )
        return;

    const bool isSymEdit = ( m_frame && m_frame->GetFrameType() == FRAME_SCH_SYMBOL_EDITOR );
    const auto boxes = itemCheckboxes();
    int        enabledCount = 0;
    const int  totalCount = static_cast<int>( boxes.size() );

    for( wxCheckBox* cb : boxes )
    {
        if( cb->GetValue() )
            ++enabledCount;
    }

    const bool isAll     = ( enabledCount == totalCount );
    const bool isNone    = ( enabledCount == 0 );
    const bool isWires   = isSymEdit ? ( enabledCount == 1 && m_cbPins->GetValue() )
                                     : ( enabledCount == 3 && m_cbWires->GetValue()
                                         && m_cbLabels->GetValue() && m_cbPins->GetValue() );
    const bool isSymbols = !isSymEdit && ( enabledCount == 2 && m_cbSymbols->GetValue()
                                           && m_cbText->GetValue() );

    const wxFont baseFont = KIUI::GetInfoFont( this );
    wxFont       boldFont = baseFont;
    boldFont.MakeBold();

    auto styleBtn =
            [&]( wxButton* aBtn, bool aActive )
            {
                if( !aBtn )
                    return;

                aBtn->SetFont( aActive ? boldFont : baseFont );
                aBtn->SetForegroundColour( aActive ? wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT )
                                                   : wxNullColour );
                aBtn->Refresh();
            };

    styleBtn( m_btnPresetAll, isAll );
    styleBtn( m_btnPresetWires, isWires );
    styleBtn( m_btnPresetSymbols, isSymbols );
    styleBtn( m_btnPresetNone, isNone );

    if( isAll )
    {
        m_statusBadge->SetLabel( _( "All" ) );
        m_statusBadge->SetFont( baseFont );
        m_statusBadge->SetForegroundColour( wxSystemSettings::GetColour( wxSYS_COLOUR_GRAYTEXT ) );
        m_statusBadge->SetToolTip( _( "All item types selectable" ) );
    }
    else
    {
        m_statusBadge->SetLabel( wxString::Format( wxS( "%d/%d" ), enabledCount, totalCount ) );
        m_statusBadge->SetFont( boldFont );
        m_statusBadge->SetForegroundColour( wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT ) );
        m_statusBadge->SetToolTip( wxString::Format( _( "Selection filter active: %d of %d item types enabled" ),
                                                     enabledCount, totalCount ) );
    }

    Layout();
}


void PANEL_SCH_SELECTION_FILTER::OnLanguageChanged( wxCommandEvent& aEvent )
{
    m_cbAllItems->SetLabel( _( "All items" ) );
    m_cbLockedItems->SetLabel( _( "Locked items" ) );
    m_cbLockedItems->SetToolTip( _( "Allow selection of locked items" ) );
    m_cbSymbols->SetLabel( _( "Symbols" ) );
    m_cbText->SetLabel( _( "Text" ) );
    m_cbWires->SetLabel( _( "Wires" ) );
    m_cbLabels->SetLabel( _( "Labels" ) );
    m_cbPins->SetLabel( _( "Pins" ) );
    m_cbGraphics->SetLabel( _( "Graphics" ) );
    m_cbImages->SetLabel( _( "Images" ) );
    m_cbRuleAreas->SetLabel( _( "Rule Areas" ) );
    m_cbOtherItems->SetLabel( _( "Other items" ) );

    const bool isSymEdit = ( m_frame && m_frame->GetFrameType() == FRAME_SCH_SYMBOL_EDITOR );

    if( m_btnPresetAll )
        m_btnPresetAll->SetLabel( _( "All" ) );
    if( m_btnPresetWires )
        m_btnPresetWires->SetLabel( isSymEdit ? _( "Pins" ) : _( "Wires" ) );
    if( m_btnPresetSymbols )
        m_btnPresetSymbols->SetLabel( _( "Symbols" ) );
    if( m_btnPresetNone )
        m_btnPresetNone->SetLabel( _( "None" ) );

    updatePresetBarState();
    m_cbAllItems->GetParent()->Layout();

    aEvent.Skip();
}


void PANEL_SCH_SELECTION_FILTER::flashCheckbox( wxCheckBox* aBox )
{
    if( !aBox )
        return;

#ifdef __WXMSW__
    // Native MSW checkboxes paint over the panel, so tint the box itself
    m_flashCounters[aBox] = m_flashSteps;
    aBox->SetBackgroundColour( flashColour( m_flashSteps ) );
    aBox->Refresh();
#else
    // Bind paint event to this panel if not already bound
    if( m_flashCounters.empty() )
    {
        Bind( wxEVT_PAINT, &PANEL_SCH_SELECTION_FILTER::onPanelPaint, this );
    }

    m_flashCounters[aBox] = m_flashSteps;
    Refresh();
#endif
}


wxColour PANEL_SCH_SELECTION_FILTER::flashColour( int aStep ) const
{
    // Blend from the panel, never from a box that may still carry a flash colour
    wxColour highlight = wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT );
    wxColour bg = GetBackgroundColour();

    return wxColour( ( highlight.Red() * aStep + bg.Red() * ( m_flashSteps - aStep ) ) / m_flashSteps,
                     ( highlight.Green() * aStep + bg.Green() * ( m_flashSteps - aStep ) ) / m_flashSteps,
                     ( highlight.Blue() * aStep + bg.Blue() * ( m_flashSteps - aStep ) ) / m_flashSteps );
}


void PANEL_SCH_SELECTION_FILTER::onFlashTimer( wxTimerEvent& aEvent )
{
    for( auto it = m_flashCounters.begin(); it != m_flashCounters.end(); )
    {
        int step = --( it->second );

#ifdef __WXMSW__
        // wxNullColour drops the override so the box inherits the panel colour again
        it->first->SetBackgroundColour( step > 0 ? flashColour( step ) : wxNullColour );
        it->first->Refresh();
#endif

        if( step <= 0 )
            it = m_flashCounters.erase( it );
        else
            ++it;
    }

    if( m_flashCounters.empty() )
    {
        m_flashTimer.Stop();

#ifndef __WXMSW__
        // Unbind paint event when no more flashing
        Unbind( wxEVT_PAINT, &PANEL_SCH_SELECTION_FILTER::onPanelPaint, this );
#endif
    }

#ifndef __WXMSW__
    Refresh();
#endif
}


void PANEL_SCH_SELECTION_FILTER::onPanelPaint( wxPaintEvent& aEvent )
{
    wxPaintDC dc( this );

    // First, let the default painting happen
    aEvent.Skip();

    // Then draw our highlights on top
    for( auto& pair : m_flashCounters )
    {
        wxCheckBox* checkbox = pair.first;
        int step = pair.second;

        if( step > 0 )
        {
            // Get the checkbox position relative to this panel
            wxPoint checkboxPos = checkbox->GetPosition();
            wxSize checkboxSize = checkbox->GetSize();
            wxRect checkboxRect( checkboxPos, checkboxSize );

            // Calculate blended color based on current flash step
            wxColour blend = flashColour( step );

            // Draw semi-transparent overlay
            wxColour overlayColor( blend.Red(), blend.Green(), blend.Blue(), 128 );
            dc.SetBrush( wxBrush( overlayColor ) );
            dc.SetPen( wxPen( overlayColor ) );
            dc.DrawRectangle( checkboxRect );
        }
    }
}


void PANEL_SCH_SELECTION_FILTER::OnFlashEvent( SCH_SELECTION_FILTER_EVENT& aEvent )
{
    const SCH_SELECTION_FILTER_OPTIONS& aOptions = aEvent.m_options;

    if( aOptions.lockedItems )
        flashCheckbox( m_cbLockedItems );

    if( aOptions.symbols )
        flashCheckbox( m_cbSymbols );

    if( aOptions.text )
        flashCheckbox( m_cbText );

    if( aOptions.wires )
        flashCheckbox( m_cbWires );

    if( aOptions.labels )
        flashCheckbox( m_cbLabels );

    if( aOptions.pins )
        flashCheckbox( m_cbPins );

    if( aOptions.graphics )
        flashCheckbox( m_cbGraphics );

    if( aOptions.images )
        flashCheckbox( m_cbImages );

    if( aOptions.ruleAreas )
        flashCheckbox( m_cbRuleAreas );

    if( aOptions.otherItems )
        flashCheckbox( m_cbOtherItems );

    // Restarting a running timer on every event would stall the fade
    if( !m_flashCounters.empty() && !m_flashTimer.IsRunning() )
        m_flashTimer.Start( 50 );
}
