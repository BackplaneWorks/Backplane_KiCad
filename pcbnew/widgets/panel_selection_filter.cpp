/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2020 Jon Evans <jon@craftyjon.com>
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

#include <pcb_base_edit_frame.h>
#include <tool/tool_manager.h>
#include <tools/pcb_selection_tool.h>
#include <widgets/panel_selection_filter.h>
#include <wx/button.h>
#include <wx/dcbuffer.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>

namespace
{
enum PCB_FILTER_PRESET
{
    PRESET_ALL = 0,
    PRESET_ROUTE,
    PRESET_PLACE,
    PRESET_ZONES,
    PRESET_NONE
};

enum PCB_FILTER_CTX_ID
{
    CTX_ONLY = wxID_HIGHEST + 50,
    CTX_INVERT,
    CTX_RESET_ALL
};
} // namespace


wxDEFINE_EVENT( EVT_PCB_SELECTION_FILTER_FLASH, PCB_SELECTION_FILTER_EVENT );

PANEL_SELECTION_FILTER::PANEL_SELECTION_FILTER( wxWindow* aParent ) :
        PANEL_SELECTION_FILTER_BASE( aParent ),
        m_frame( dynamic_cast<PCB_BASE_EDIT_FRAME*>( aParent ) ),
        m_onlyCheckbox( nullptr ),
        m_btnPresetAll( nullptr ),
        m_btnPresetRoute( nullptr ),
        m_btnPresetPlace( nullptr ),
        m_btnPresetZones( nullptr ),
        m_btnPresetNone( nullptr ),
        m_statusBadge( nullptr )
{
    wxFont font = KIUI::GetInfoFont( this );
    m_cbLockedItems->SetFont( font );
    m_cbFootprints->SetFont( font );
    m_cbText->SetFont( font );
    m_cbTracks->SetFont( font );
    m_cbVias->SetFont( font );
    m_cbPads->SetFont( font );
    m_cbGraphics->SetFont( font );
    m_cbZones->SetFont( font );
    m_cbKeepouts->SetFont( font );
    m_cbDimensions->SetFont( font );
    m_cbPoints->SetFont( font );
    m_cbGridItems->SetFont( font );
    m_cbOtherItems->SetFont( font );
    m_cbAllItems->SetFont( font );

    // Add compact workflow preset strip above the base checkbox grid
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

        m_btnPresetAll   = makePresetBtn( _( "All" ), _( "Select all item types" ), PRESET_ALL );
        m_btnPresetRoute = makePresetBtn( _( "Route" ), _( "Tracks, vias, and pads only" ), PRESET_ROUTE );
        m_btnPresetPlace = makePresetBtn( _( "Place" ), _( "Footprints and text only" ), PRESET_PLACE );
        m_btnPresetZones = makePresetBtn( _( "Zones" ), _( "Zones and rule areas only" ), PRESET_ZONES );
        m_btnPresetNone  = makePresetBtn( _( "None" ), _( "Clear all item types" ), PRESET_NONE );

        presetSizer->AddStretchSpacer( 1 );

        m_statusBadge = new wxStaticText( this, wxID_ANY, wxEmptyString );
        m_statusBadge->SetFont( font );
        presetSizer->Add( m_statusBadge, 0, wxALIGN_CENTER_VERTICAL | wxLEFT, FromDIP( 4 ) );

        outerSizer->Add( presetSizer, 0, wxEXPAND | wxLEFT | wxRIGHT | wxTOP, FromDIP( 4 ) );
        outerSizer->Add( baseSizer, 1, wxEXPAND );

        SetSizer( outerSizer );
        Layout();
    }

    SetBorders( true, false, false, false );

    wxASSERT( m_frame );
    m_tool = m_frame->GetToolManager()->GetTool<PCB_SELECTION_TOOL>();
    wxASSERT( m_tool );

    for( wxCheckBox* cb : itemCheckboxes() )
    {
        cb->SetToolTip( _( "Right-click or Alt+click to solo (Alt+click again to restore)" ) );
        cb->Bind( wxEVT_RIGHT_DOWN, &PANEL_SELECTION_FILTER::onRightClick, this );
        cb->Bind( wxEVT_LEFT_DOWN, &PANEL_SELECTION_FILTER::onCheckboxLeftDown, this );
        cb->Bind( wxEVT_LEFT_DCLICK, &PANEL_SELECTION_FILTER::onCheckboxDClick, this );
    }

    PCB_SELECTION_FILTER_OPTIONS& opts = m_tool->GetFilter();
    SetCheckboxesFromFilter( opts );

    m_frame->Bind( EDA_LANG_CHANGED, &PANEL_SELECTION_FILTER::OnLanguageChanged, this );

    SetMinSize( GetBestSize() );

    m_flashSteps = 10;
    m_flashTimer.SetOwner( this );
    Bind( wxEVT_TIMER, &PANEL_SELECTION_FILTER::onFlashTimer, this );
    aParent->Bind( EVT_PCB_SELECTION_FILTER_FLASH, &PANEL_SELECTION_FILTER::OnFlashEvent, this );
}


PANEL_SELECTION_FILTER::~PANEL_SELECTION_FILTER()
{
    // Stop any active flashing
    m_flashTimer.Stop();

#ifndef __WXMSW__
    if( !m_flashCounters.empty() )
    {
        Unbind( wxEVT_PAINT, &PANEL_SELECTION_FILTER::onPanelPaint, this );
    }
#endif

    m_flashCounters.clear();

    m_frame->Unbind( EDA_LANG_CHANGED, &PANEL_SELECTION_FILTER::OnLanguageChanged, this );
    m_frame->Unbind( EVT_PCB_SELECTION_FILTER_FLASH, &PANEL_SELECTION_FILTER::OnFlashEvent, this );
}


void PANEL_SELECTION_FILTER::SetCheckboxesFromFilter( PCB_SELECTION_FILTER_OPTIONS& aOptions )
{
    Freeze();

    m_cbLockedItems->SetValue( aOptions.lockedItems );
    m_cbFootprints->SetValue( aOptions.footprints );
    m_cbText->SetValue( aOptions.text );
    m_cbTracks->SetValue( aOptions.tracks );
    m_cbVias->SetValue( aOptions.vias );
    m_cbPads->SetValue( aOptions.pads );
    m_cbGraphics->SetValue( aOptions.graphics );
    m_cbZones->SetValue( aOptions.zones );
    m_cbKeepouts->SetValue( aOptions.keepouts );
    m_cbDimensions->SetValue( aOptions.dimensions );
    m_cbPoints->SetValue( aOptions.points );
    m_cbGridItems->SetValue( aOptions.gridItems );
    m_cbOtherItems->SetValue( aOptions.otherItems );

    m_cbAllItems->SetValue( aOptions.All() );
    updatePresetBarState();

    Thaw();
}


void PANEL_SELECTION_FILTER::OnFilterChanged( wxCommandEvent& aEvent )
{
    if( aEvent.GetEventObject() == m_cbAllItems )
    {
        bool newState = m_cbAllItems->GetValue();

        m_cbFootprints->SetValue( newState );
        m_cbText->SetValue( newState );
        m_cbTracks->SetValue( newState );
        m_cbVias->SetValue( newState );
        m_cbPads->SetValue( newState );
        m_cbGraphics->SetValue( newState );
        m_cbZones->SetValue( newState );
        m_cbKeepouts->SetValue( newState );
        m_cbDimensions->SetValue( newState );
        m_cbPoints->SetValue( newState );
        m_cbGridItems->SetValue( newState );
        m_cbOtherItems->SetValue( newState );
    }

    PCB_SELECTION_FILTER_OPTIONS& opts = m_tool->GetFilter();

    // If any of the other checkboxes turned off, turn off the All Items checkbox
    bool allChecked = setFilterFromCheckboxes( opts );
    m_cbAllItems->SetValue( allChecked );
    updatePresetBarState();
}


bool PANEL_SELECTION_FILTER::setFilterFromCheckboxes( PCB_SELECTION_FILTER_OPTIONS& aOptions )
{
    aOptions.lockedItems = m_cbLockedItems->GetValue();
    aOptions.footprints  = m_cbFootprints->GetValue();
    aOptions.text        = m_cbText->GetValue();
    aOptions.tracks      = m_cbTracks->GetValue();
    aOptions.vias        = m_cbVias->GetValue();
    aOptions.pads        = m_cbPads->GetValue();
    aOptions.graphics    = m_cbGraphics->GetValue();
    aOptions.zones       = m_cbZones->GetValue();
    aOptions.keepouts    = m_cbKeepouts->GetValue();
    aOptions.dimensions  = m_cbDimensions->GetValue();
    aOptions.points      = m_cbPoints->GetValue();
    aOptions.gridItems = m_cbGridItems->GetValue();
    aOptions.otherItems  = m_cbOtherItems->GetValue();

    return aOptions.All();
}


void PANEL_SELECTION_FILTER::onRightClick( wxMouseEvent& aEvent )
{
    wxMenu menu;

    wxCheckBox* cb = dynamic_cast<wxCheckBox*>( aEvent.GetEventObject() );

    if( !cb )
        return;

    m_onlyCheckbox = cb;

    wxString label;
    label.Printf( _( "Only %s" ), cb->GetLabel().Lower() );

    menu.Append( new wxMenuItem( &menu, CTX_ONLY, label, wxEmptyString, wxITEM_NORMAL ) );
    menu.AppendSeparator();
    menu.Append( new wxMenuItem( &menu, CTX_INVERT, _( "Invert Filter" ), wxEmptyString, wxITEM_NORMAL ) );
    menu.Append( new wxMenuItem( &menu, CTX_RESET_ALL, _( "Reset All" ), wxEmptyString, wxITEM_NORMAL ) );

    menu.Bind( wxEVT_COMMAND_MENU_SELECTED, &PANEL_SELECTION_FILTER::onPopupSelection, this );

    PopupMenu( &menu );
}


void PANEL_SELECTION_FILTER::onCheckboxLeftDown( wxMouseEvent& aEvent )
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


void PANEL_SELECTION_FILTER::onCheckboxDClick( wxMouseEvent& aEvent )
{
    if( wxCheckBox* cb = dynamic_cast<wxCheckBox*>( aEvent.GetEventObject() ) )
    {
        soloCheckbox( cb );
        return;
    }

    aEvent.Skip();
}


void PANEL_SELECTION_FILTER::onPopupSelection( wxCommandEvent& aEvent )
{
    switch( aEvent.GetId() )
    {
    case CTX_ONLY:
        if( m_onlyCheckbox )
            soloCheckbox( m_onlyCheckbox );
        break;

    case CTX_INVERT:
        invertFilter();
        break;

    case CTX_RESET_ALL:
        applyPreset( PRESET_ALL );
        break;

    default:
        break;
    }

    m_onlyCheckbox = nullptr;
}


std::vector<wxCheckBox*> PANEL_SELECTION_FILTER::itemCheckboxes() const
{
    return { m_cbFootprints, m_cbText,     m_cbTracks,     m_cbVias,
             m_cbPads,       m_cbGraphics, m_cbZones,      m_cbKeepouts,
             m_cbDimensions, m_cbPoints,   m_cbGridItems,  m_cbOtherItems };
}


void PANEL_SELECTION_FILTER::soloCheckbox( wxCheckBox* aBox )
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


void PANEL_SELECTION_FILTER::invertFilter()
{
    m_preSoloSnapshot.clear();

    Freeze();

    for( wxCheckBox* cb : itemCheckboxes() )
        cb->SetValue( !cb->GetValue() );

    Thaw();

    wxCommandEvent dummy;
    OnFilterChanged( dummy );
}


void PANEL_SELECTION_FILTER::applyPreset( int aPresetId )
{
    m_preSoloSnapshot.clear();

    Freeze();

    for( wxCheckBox* cb : itemCheckboxes() )
        cb->SetValue( aPresetId == PRESET_ALL );

    switch( aPresetId )
    {
    case PRESET_ROUTE:
        m_cbTracks->SetValue( true );
        m_cbVias->SetValue( true );
        m_cbPads->SetValue( true );
        break;

    case PRESET_PLACE:
        m_cbFootprints->SetValue( true );
        m_cbText->SetValue( true );
        break;

    case PRESET_ZONES:
        m_cbZones->SetValue( true );
        m_cbKeepouts->SetValue( true );
        break;

    case PRESET_ALL:
    case PRESET_NONE:
    default:
        break;
    }

    Thaw();

    wxCommandEvent dummy;
    OnFilterChanged( dummy );
}


void PANEL_SELECTION_FILTER::updatePresetBarState()
{
    if( !m_statusBadge )
        return;

    const auto boxes = itemCheckboxes();
    int        enabledCount = 0;
    const int  totalCount = static_cast<int>( boxes.size() );

    for( wxCheckBox* cb : boxes )
    {
        if( cb->GetValue() )
            ++enabledCount;
    }

    const bool isAll   = ( enabledCount == totalCount );
    const bool isNone  = ( enabledCount == 0 );
    const bool isRoute = ( enabledCount == 3 && m_cbTracks->GetValue() && m_cbVias->GetValue()
                           && m_cbPads->GetValue() );
    const bool isPlace = ( enabledCount == 2 && m_cbFootprints->GetValue() && m_cbText->GetValue() );
    const bool isZones = ( enabledCount == 2 && m_cbZones->GetValue() && m_cbKeepouts->GetValue() );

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
    styleBtn( m_btnPresetRoute, isRoute );
    styleBtn( m_btnPresetPlace, isPlace );
    styleBtn( m_btnPresetZones, isZones );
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


void PANEL_SELECTION_FILTER::OnLanguageChanged( wxCommandEvent& aEvent )
{
    m_cbAllItems->SetLabel( _( "All items" ) );
    m_cbLockedItems->SetLabel( _( "Locked items" ) );
    m_cbLockedItems->SetToolTip( _( "Allow selection of locked items" ) );
    m_cbFootprints->SetLabel( _( "Footprints" ) );
    m_cbText->SetLabel( _( "Text" ) );
    m_cbTracks->SetLabel( _( "Tracks" ) );
    m_cbVias->SetLabel( _( "Vias" ) );
    m_cbPads->SetLabel( _( "Pads" ) );
    m_cbGraphics->SetLabel( _( "Graphics" ) );
    m_cbZones->SetLabel( _( "Zones" ) );
    m_cbKeepouts->SetLabel( _( "Rule Areas" ) );
    m_cbDimensions->SetLabel( _( "Dimensions" ) );
    m_cbPoints->SetLabel( _( "Points" ) );
    m_cbGridItems->SetLabel( _( "Grid Items" ) );
    m_cbOtherItems->SetLabel( _( "Other items" ) );

    if( m_btnPresetAll )
        m_btnPresetAll->SetLabel( _( "All" ) );
    if( m_btnPresetRoute )
        m_btnPresetRoute->SetLabel( _( "Route" ) );
    if( m_btnPresetPlace )
        m_btnPresetPlace->SetLabel( _( "Place" ) );
    if( m_btnPresetZones )
        m_btnPresetZones->SetLabel( _( "Zones" ) );
    if( m_btnPresetNone )
        m_btnPresetNone->SetLabel( _( "None" ) );

    updatePresetBarState();
    m_cbAllItems->GetParent()->Layout();

    aEvent.Skip();
}


void PANEL_SELECTION_FILTER::flashCheckbox( wxCheckBox* aBox )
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
        Bind( wxEVT_PAINT, &PANEL_SELECTION_FILTER::onPanelPaint, this );
    }

    m_flashCounters[aBox] = m_flashSteps;
    Refresh();
#endif
}


wxColour PANEL_SELECTION_FILTER::flashColour( int aStep ) const
{
    // Blend from the panel, never from a box that may still carry a flash colour
    wxColour highlight = wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT );
    wxColour bg = GetBackgroundColour();

    return wxColour( ( highlight.Red() * aStep + bg.Red() * ( m_flashSteps - aStep ) ) / m_flashSteps,
                     ( highlight.Green() * aStep + bg.Green() * ( m_flashSteps - aStep ) ) / m_flashSteps,
                     ( highlight.Blue() * aStep + bg.Blue() * ( m_flashSteps - aStep ) ) / m_flashSteps );
}


void PANEL_SELECTION_FILTER::onFlashTimer( wxTimerEvent& aEvent )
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
        Unbind( wxEVT_PAINT, &PANEL_SELECTION_FILTER::onPanelPaint, this );
#endif
    }

#ifndef __WXMSW__
    Refresh();
#endif
}


void PANEL_SELECTION_FILTER::onPanelPaint( wxPaintEvent& aEvent )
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


void PANEL_SELECTION_FILTER::OnFlashEvent( PCB_SELECTION_FILTER_EVENT& aEvent )
{
    const PCB_SELECTION_FILTER_OPTIONS& aOptions = aEvent.m_options;

    if( aOptions.lockedItems )
        flashCheckbox( m_cbLockedItems );

    if( aOptions.footprints )
        flashCheckbox( m_cbFootprints );

    if( aOptions.text )
        flashCheckbox( m_cbText );

    if( aOptions.tracks )
        flashCheckbox( m_cbTracks );

    if( aOptions.vias )
        flashCheckbox( m_cbVias );

    if( aOptions.pads )
        flashCheckbox( m_cbPads );

    if( aOptions.graphics )
        flashCheckbox( m_cbGraphics );

    if( aOptions.zones )
        flashCheckbox( m_cbZones );

    if( aOptions.keepouts )
        flashCheckbox( m_cbKeepouts );

    if( aOptions.dimensions )
        flashCheckbox( m_cbDimensions );

    if( aOptions.points )
        flashCheckbox( m_cbPoints );

    if( aOptions.gridItems )
        flashCheckbox( m_cbGridItems );

    if( aOptions.otherItems )
        flashCheckbox( m_cbOtherItems );

    // Restarting a running timer on every event would stall the fade
    if( !m_flashCounters.empty() && !m_flashTimer.IsRunning() )
        m_flashTimer.Start( 50 );
}
