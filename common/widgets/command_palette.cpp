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
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <widgets/command_palette.h>

#include <algorithm>
#include <cctype>
#include <map>

#include <wx/dcclient.h>
#include <wx/settings.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/vlbox.h>

#include <bitmaps.h>
#include <eda_base_frame.h>
#include <hotkeys_basic.h>
#include <tool/action_manager.h>
#include <tool/selection.h>
#include <tool/tool_action.h>
#include <tool/tool_manager.h>
#include <tool/tools_holder.h>

namespace
{
/// Rows shown before the list scrolls
const int VISIBLE_ROWS = 12;

/// Commands run in this session, per kind of frame, the latest first
std::map<FRAME_T, std::vector<std::string>>& recentByFrame()
{
    static std::map<FRAME_T, std::vector<std::string>> s_recent;
    return s_recent;
}


std::map<FRAME_T, COMMAND_PALETTE_PROVIDER>& providers()
{
    static std::map<FRAME_T, COMMAND_PALETTE_PROVIDER> s_providers;
    return s_providers;
}


wxColour blend( const wxColour& aA, const wxColour& aB, double aT )
{
    return wxColour( (unsigned char) ( aA.Red() + ( aB.Red() - aA.Red() ) * aT ),
                     (unsigned char) ( aA.Green() + ( aB.Green() - aA.Green() ) * aT ),
                     (unsigned char) ( aA.Blue() + ( aB.Blue() - aA.Blue() ) * aT ) );
}
} // namespace


/**
 * The result rows, drawn by hand: icon, name with the matched letters emphasised, the tool the
 * command belongs to, and its hotkey in a key cap at the right.
 */
class COMMAND_PALETTE_LIST : public wxVListBox
{
public:
    COMMAND_PALETTE_LIST( wxWindow* aParent, const COMMAND_PALETTE_MODEL& aModel,
                          const std::vector<COMMAND_PALETTE_MATCH>& aMatches ) :
            wxVListBox( aParent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_NONE ),
            m_model( aModel ),
            m_matches( aMatches )
    {
        m_normal = GetFont();
        m_bold = m_normal.Bold();
        m_small = m_normal.Smaller();

        wxClientDC dc( this );
        dc.SetFont( m_normal );
        m_rowHeight = dc.GetCharHeight() + FromDIP( 14 );
        m_iconSize = FromDIP( 16 );

        SetBackgroundColour( wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW ) );
    }

    int RowHeight() const { return m_rowHeight; }

protected:
    wxCoord OnMeasureItem( size_t aRow ) const override { return m_rowHeight; }

    void OnDrawBackground( wxDC& aDc, const wxRect& aRect, size_t aRow ) const override
    {
        wxColour bg = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW );

        if( IsSelected( aRow ) )
            bg = wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT );

        aDc.SetBrush( wxBrush( bg ) );
        aDc.SetPen( *wxTRANSPARENT_PEN );
        aDc.DrawRectangle( aRect );
    }

    void OnDrawItem( wxDC& aDc, const wxRect& aRect, size_t aRow ) const override
    {
        if( aRow >= m_matches.size() )
            return;

        const COMMAND_PALETTE_MATCH& match = m_matches[aRow];
        const COMMAND_PALETTE_ENTRY& entry = m_model.Entries()[match.entry];
        const bool                   selected = IsSelected( aRow );

        const wxColour bg = wxSystemSettings::GetColour( selected ? wxSYS_COLOUR_HIGHLIGHT
                                                                  : wxSYS_COLOUR_WINDOW );
        wxColour       fg = wxSystemSettings::GetColour( selected ? wxSYS_COLOUR_HIGHLIGHTTEXT
                                                                  : wxSYS_COLOUR_WINDOWTEXT );

        if( !entry.enabled )
            fg = blend( fg, bg, 0.55 );

        const wxColour dim = blend( fg, bg, 0.45 );
        const wxColour accent = selected ? fg
                                         : blend( wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT ),
                                                  fg, 0.25 );

        const int pad = FromDIP( 10 );
        int       x = aRect.x + pad;
        const int midY = aRect.y + aRect.height / 2;

        // Icon, or a tick for a toggle that is on
        if( entry.checked )
        {
            aDc.SetFont( m_bold );
            aDc.SetTextForeground( accent );

            wxString tick = wxString::FromUTF8( "\xE2\x9C\x93" );
            wxSize   ext = aDc.GetTextExtent( tick );

            aDc.DrawText( tick, x + ( m_iconSize - ext.x ) / 2, midY - ext.y / 2 );
        }
        else if( entry.icon > 0 )
        {
            wxBitmap bmp = KiBitmapBundle( static_cast<BITMAPS>( entry.icon ) )
                                   .GetBitmap( wxSize( m_iconSize, m_iconSize ) );

            if( bmp.IsOk() )
            {
                if( !entry.enabled )
                    bmp = bmp.ConvertToDisabled();

                aDc.DrawBitmap( bmp, x, midY - bmp.GetLogicalHeight() / 2, true );
            }
        }

        x += m_iconSize + pad;

        // Hotkey key cap at the right
        int right = aRect.GetRight() - pad;

        if( !entry.hotkey.empty() )
        {
            aDc.SetFont( m_small );

            wxSize ext = aDc.GetTextExtent( entry.hotkey );
            int    capPad = FromDIP( 6 );
            wxRect cap( right - ext.x - 2 * capPad, midY - ext.y / 2 - FromDIP( 2 ),
                        ext.x + 2 * capPad, ext.y + FromDIP( 4 ) );

            aDc.SetPen( wxPen( blend( fg, bg, 0.7 ) ) );
            aDc.SetBrush( wxBrush( blend( fg, bg, 0.9 ) ) );
            aDc.DrawRoundedRectangle( cap, FromDIP( 3 ) );

            aDc.SetTextForeground( entry.enabled ? fg : dim );
            aDc.DrawText( entry.hotkey, cap.x + capPad, midY - ext.y / 2 );

            right = cap.x - pad;
        }

        // Category, right aligned before the key cap
        if( !entry.category.empty() )
        {
            aDc.SetFont( m_small );

            wxSize ext = aDc.GetTextExtent( entry.category );

            if( right - ext.x > x + FromDIP( 80 ) )
            {
                aDc.SetTextForeground( dim );
                aDc.DrawText( entry.category, right - ext.x, midY - ext.y / 2 );
                right -= ext.x + pad;
            }
        }

        // Label, in runs of matched and unmatched letters
        wxDCClipper clip( aDc, wxRect( x, aRect.y, std::max( right - x, 0 ), aRect.height ) );

        size_t pos = 0;
        size_t next = 0;   // index into match.positions

        aDc.SetFont( m_normal );
        const int textY = midY - aDc.GetCharHeight() / 2;

        while( pos < entry.label.length() )
        {
            while( next < match.positions.size() && (size_t) match.positions[next] < pos )
                ++next;

            const bool hit = next < match.positions.size() && (size_t) match.positions[next] == pos;
            size_t     end = pos + 1;

            if( hit )
            {
                size_t k = next + 1;

                while( k < match.positions.size() && (size_t) match.positions[k] == end )
                {
                    ++end;
                    ++k;
                }
            }
            else
            {
                end = next < match.positions.size() ? (size_t) match.positions[next]
                                                    : entry.label.length();
            }

            wxString run = entry.label.Mid( pos, end - pos );

            aDc.SetFont( hit ? m_bold : m_normal );
            aDc.SetTextForeground( hit ? accent : fg );
            aDc.DrawText( run, x, textY );

            x += aDc.GetTextExtent( run ).x;
            pos = end;
        }

        // A place shows what it is beside its name: the value of a footprint, say
        if( entry.scope != 0 && !entry.detail.empty() )
        {
            aDc.SetFont( m_small );
            aDc.SetTextForeground( dim );
            aDc.DrawText( entry.detail, x + pad, midY - aDc.GetCharHeight() / 2 );
        }
    }

private:
    const COMMAND_PALETTE_MODEL&              m_model;
    const std::vector<COMMAND_PALETTE_MATCH>& m_matches;

    wxFont m_normal;
    wxFont m_bold;
    wxFont m_small;
    int    m_rowHeight;
    int    m_iconSize;
};


void COMMAND_PALETTE::RegisterProvider( FRAME_T aFrameType, COMMAND_PALETTE_PROVIDER aProvider )
{
    if( aProvider )
        providers()[aFrameType] = std::move( aProvider );
    else
        providers().erase( aFrameType );
}


std::function<void()> COMMAND_PALETTE::ChosenRun() const
{
    auto it = m_itemRuns.find( m_chosen );

    return it == m_itemRuns.end() ? std::function<void()>() : it->second;
}


wxString COMMAND_PALETTE::scopeHint() const
{
    // "@ Footprint   # Net   : Layer", from what the provider supplied
    std::vector<wchar_t> seen;
    wxString             hint;

    for( const COMMAND_PALETTE_ENTRY& entry : m_model.Entries() )
    {
        if( entry.scope == 0 || std::find( seen.begin(), seen.end(), entry.scope ) != seen.end() )
            continue;

        seen.push_back( entry.scope );

        if( !hint.empty() )
            hint += wxS( "   " );

        hint += wxString( wxUniChar( entry.scope ) ) + wxS( " " ) + entry.category;
    }

    return hint;
}


wxString COMMAND_PALETTE::CategoryFromActionName( const std::string& aActionName )
{
    // [app.]Tool.action: the part before the last dot, without the application
    size_t last = aActionName.rfind( '.' );

    if( last == std::string::npos || last == 0 )
        return wxEmptyString;

    size_t      first = aActionName.rfind( '.', last - 1 );

    // "app.action" names no tool; the application's name would say nothing
    if( first == std::string::npos )
        return wxEmptyString;

    std::string tool = aActionName.substr( first == std::string::npos ? 0 : first + 1,
                                           first == std::string::npos ? last : last - first - 1 );

    // "InteractiveRouter" reads better as "Interactive Router"; "PNSRouter" stays whole words
    wxString out;

    for( size_t i = 0; i < tool.size(); ++i )
    {
        char c = tool[i];

        if( c == '_' )
        {
            out += ' ';
            continue;
        }

        if( i > 0 && std::isupper( (unsigned char) c ) )
        {
            bool prevLower = std::islower( (unsigned char) tool[i - 1] )
                             || std::isdigit( (unsigned char) tool[i - 1] );
            bool nextLower = i + 1 < tool.size() && std::islower( (unsigned char) tool[i + 1] );

            if( prevLower || ( nextLower && std::isupper( (unsigned char) tool[i - 1] ) ) )
                out += ' ';
        }

        out += i == 0 ? (char) std::toupper( (unsigned char) c ) : c;
    }

    return out;
}


std::vector<COMMAND_PALETTE_ENTRY> COMMAND_PALETTE::CollectCommands( TOOL_MANAGER* aToolManager )
{
    std::vector<COMMAND_PALETTE_ENTRY> entries;

    if( !aToolManager || !aToolManager->GetActionManager() )
        return entries;

    ACTION_MANAGER* actionMgr = aToolManager->GetActionManager();
    TOOLS_HOLDER*   holder = aToolManager->GetToolHolder();
    SELECTION       empty;
    SELECTION&      selection = holder ? holder->GetCurrentSelection() : empty;

    for( const auto& [name, action] : actionMgr->GetActions() )
    {
        // Notifications are not commands, and neither is the palette itself
        if( !action || action->IsNotification() || name == "common.SuiteControl.commandPalette" )
            continue;

        wxString label = action->GetMenuLabel();

        if( label.empty() )
            continue;

        // Actions of tools this frame does not have (another editor's, in the same library)
        if( !aToolManager->FindTool( action->GetToolName() ) )
            continue;

        COMMAND_PALETTE_ENTRY entry;

        if( const ACTION_CONDITIONS* cond = actionMgr->GetCondition( *action ) )
        {
            if( !cond->showCondition( selection ) )
                continue;

            entry.enabled = cond->GetHotkeyCondition()( selection );
            entry.checked = cond->checkCondition( selection );
        }

        label.Replace( wxS( "&&" ), wxS( "\x01" ) );
        label.Replace( wxS( "&" ), wxEmptyString );
        label.Replace( wxS( "\x01" ), wxS( "&" ) );

        entry.id = name;
        entry.label = label;
        entry.detail = action->GetDescription();
        entry.category = CategoryFromActionName( name );
        entry.icon = static_cast<int>( action->GetIcon() );

        if( int hotkey = action->GetHotKey() )
            entry.hotkey = KeyNameFromKeyCode( hotkey );

        entries.push_back( std::move( entry ) );
    }

    return entries;
}


COMMAND_PALETTE::COMMAND_PALETTE( EDA_BASE_FRAME* aParent ) :
        wxDialog( aParent, wxID_ANY, _( "Command Palette" ), wxDefaultPosition, wxDefaultSize,
                  wxBORDER_SIMPLE | wxFRAME_FLOAT_ON_PARENT | wxFRAME_NO_TASKBAR ),
        m_search( nullptr ),
        m_list( nullptr ),
        m_status( nullptr ),
        m_closing( false ),
        m_wasActive( false )
{
    std::vector<COMMAND_PALETTE_ENTRY> entries = CollectCommands( aParent->GetToolManager() );

    auto provider = providers().find( aParent->GetFrameType() );

    if( provider != providers().end() )
    {
        std::vector<COMMAND_PALETTE_ITEM> items;

        provider->second( aParent, items );
        entries.reserve( entries.size() + items.size() );

        for( COMMAND_PALETTE_ITEM& item : items )
        {
            // Only scoped items with something to do; a clash with an action's name is dropped
            if( item.entry.scope == 0 || !item.run || item.entry.id.empty()
                || !m_itemRuns.emplace( item.entry.id, std::move( item.run ) ).second )
            {
                continue;
            }

            entries.push_back( std::move( item.entry ) );
        }
    }

    m_model.SetEntries( std::move( entries ) );
    m_model.SetRecent( recentByFrame()[aParent->GetFrameType()] );

    const int margin = FromDIP( 8 );

    wxBoxSizer* sizer = new wxBoxSizer( wxVERTICAL );

    m_search = new wxTextCtrl( this, wxID_ANY, wxEmptyString, wxDefaultPosition, wxDefaultSize,
                               wxTE_PROCESS_ENTER );

    wxString scopes = scopeHint();

    if( scopes.empty() )
        m_search->SetHint( _( "Type a command: route, zone fill, flip, 3d..." ) );
    else
        m_search->SetHint( _( "Type a command, or go to:" ) + wxS( "   " ) + scopes );

    m_search->SetFont( m_search->GetFont().Larger() );
    sizer->Add( m_search, 0, wxEXPAND | wxALL, margin );

    m_list = new COMMAND_PALETTE_LIST( this, m_model, m_matches );
    sizer->Add( m_list, 1, wxEXPAND | wxLEFT | wxRIGHT, 1 );

    m_status = new wxStaticText( this, wxID_ANY, wxEmptyString );
    m_status->SetFont( m_status->GetFont().Smaller() );
    m_status->SetForegroundColour( blend( wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOWTEXT ),
                                          wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW ), 0.4 ) );
    sizer->Add( m_status, 0, wxEXPAND | wxALL, margin );

    SetSizer( sizer );

    // Over the top of the frame, a third of the way across at most
    wxRect parent = aParent->GetScreenRect();
    int    width = std::min( FromDIP( 640 ), std::max( parent.width - FromDIP( 40 ), FromDIP( 280 ) ) );
    int    height = m_search->GetBestSize().y + m_status->GetBestSize().y + 4 * margin
                    + VISIBLE_ROWS * m_list->RowHeight() + 2;

    height = std::min( height, std::max( parent.height - FromDIP( 80 ), FromDIP( 200 ) ) );

    SetSize( parent.x + ( parent.width - width ) / 2,
             parent.y + std::min( parent.height / 7, FromDIP( 120 ) ), width, height );

    m_search->Bind( wxEVT_TEXT, &COMMAND_PALETTE::onText, this );
    m_search->Bind( wxEVT_TEXT_ENTER,
                    [this]( wxCommandEvent& )
                    {
                        accept();
                    } );
    m_list->Bind( wxEVT_LEFT_UP, &COMMAND_PALETTE::onListClick, this );
    m_list->Bind( wxEVT_MOTION, &COMMAND_PALETTE::onListMotion, this );
    Bind( wxEVT_CHAR_HOOK, &COMMAND_PALETTE::onCharHook, this );
    Bind( wxEVT_ACTIVATE, &COMMAND_PALETTE::onActivate, this );

    refilter();
    m_search->SetFocus();
}


bool COMMAND_PALETTE::Run( EDA_BASE_FRAME* aFrame )
{
    if( !aFrame || !aFrame->GetToolManager() )
        return false;

    std::string           chosen;
    std::function<void()> itemRun;

    {
        COMMAND_PALETTE palette( aFrame );

        if( palette.ShowModal() != wxID_OK )
            return false;

        chosen = palette.Chosen();
        itemRun = palette.ChosenRun();
    }

    TOOL_MANAGER* toolMgr = aFrame->GetToolManager();
    TOOL_ACTION*  action = itemRun ? nullptr : toolMgr->GetActionManager()->FindAction( chosen );

    if( !action && !itemRun )
        return false;

    std::vector<std::string>& recent = recentByFrame()[aFrame->GetFrameType()];

    recent.erase( std::remove( recent.begin(), recent.end(), chosen ), recent.end() );
    recent.insert( recent.begin(), chosen );

    if( recent.size() > COMMAND_PALETTE_MODEL::MAX_RECENT )
        recent.resize( COMMAND_PALETTE_MODEL::MAX_RECENT );

    if( itemRun )
    {
        // A place to go to: the palette is gone, the frame has the focus back
        itemRun();
        return true;
    }

    // Posted, not run: the palette's own handler returns first, so the command starts from a
    // clean tool stack exactly as it does from a menu.
    toolMgr->PostAction( *action );
    return true;
}


void COMMAND_PALETTE::refilter()
{
    m_matches = m_model.Filter( m_search->GetValue() );

    m_list->SetItemCount( m_matches.size() );
    m_list->SetSelection( m_matches.empty() ? wxNOT_FOUND : 0 );

    if( !m_matches.empty() )
        m_list->ScrollToRow( 0 );

    m_list->Refresh();

    wxString hint = wxString::FromUTF8( "\xE2\x86\x91\xE2\x86\x93 " ) + _( "choose" )
                    + wxS( "    Enter " ) + _( "run" ) + wxS( "    Esc " ) + _( "close" );

    if( m_matches.empty() )
    {
        m_status->SetLabel( _( "No command matches." ) );
    }
    else
    {
        m_status->SetLabel( wxString::Format( wxPLURAL( "%d command", "%d commands", m_matches.size() ),
                                              (int) m_matches.size() )
                            + wxS( "        " ) + hint );
    }
}


void COMMAND_PALETTE::moveSelection( int aDelta )
{
    if( m_matches.empty() )
        return;

    int count = (int) m_matches.size();
    int sel = m_list->GetSelection();

    if( sel == wxNOT_FOUND )
        sel = 0;
    else if( std::abs( aDelta ) == 1 )
        sel = ( sel + aDelta + count ) % count;   // the arrows wrap around
    else
        sel = std::clamp( sel + aDelta, 0, count - 1 );

    m_list->SetSelection( sel );
}


void COMMAND_PALETTE::accept()
{
    int sel = m_list->GetSelection();

    if( sel == wxNOT_FOUND || sel >= (int) m_matches.size() )
        return;

    const COMMAND_PALETTE_ENTRY& entry = m_model.Entries()[m_matches[sel].entry];

    // A command that cannot run now stays put, so the person sees why nothing happened
    if( !entry.enabled )
    {
        m_status->SetLabel( wxString::Format( _( "\"%s\" is not available right now." ), entry.label ) );
        wxBell();
        return;
    }

    m_chosen = entry.id;
    m_closing = true;
    EndModal( wxID_OK );
}


void COMMAND_PALETTE::dismiss()
{
    if( m_closing || !IsModal() )
        return;

    m_closing = true;
    EndModal( wxID_CANCEL );
}


void COMMAND_PALETTE::onText( wxCommandEvent& aEvent )
{
    refilter();
}


void COMMAND_PALETTE::onCharHook( wxKeyEvent& aEvent )
{
    switch( aEvent.GetKeyCode() )
    {
    case WXK_ESCAPE:
        // The first Esc empties the box, the second closes the palette
        if( !m_search->IsEmpty() )
            m_search->Clear();
        else
            dismiss();

        break;

    case WXK_RETURN:
    case WXK_NUMPAD_ENTER: accept();                      break;
    case WXK_UP:           moveSelection( -1 );           break;
    case WXK_DOWN:         moveSelection( 1 );            break;
    case WXK_PAGEUP:       moveSelection( -VISIBLE_ROWS ); break;
    case WXK_PAGEDOWN:     moveSelection( VISIBLE_ROWS );  break;

    case WXK_TAB:
        moveSelection( aEvent.ShiftDown() ? -1 : 1 );
        break;

    default:
        // Ctrl+N / Ctrl+P move too, for hands that stay on the home row; the key that opened
        // the palette puts it away again.
        if( aEvent.ControlDown() && !aEvent.AltDown() && !aEvent.ShiftDown() )
        {
            int key = aEvent.GetKeyCode();

            if( key == 'N' )
            {
                moveSelection( 1 );
                break;
            }
            else if( key == 'P' )
            {
                moveSelection( -1 );
                break;
            }
            else if( key == 'K' )
            {
                dismiss();
                break;
            }
        }

        aEvent.Skip();
        break;
    }
}


void COMMAND_PALETTE::onActivate( wxActivateEvent& aEvent )
{
    aEvent.Skip();

    if( aEvent.GetActive() )
    {
        m_wasActive = true;
        return;
    }

    // Clicking anywhere else puts the palette away.  Some window managers deactivate a dialog
    // once while it is being shown, before it was ever active: that is not the person leaving.
    if( m_wasActive && IsModal() )
        CallAfter( &COMMAND_PALETTE::dismiss );
}


void COMMAND_PALETTE::onListClick( wxMouseEvent& aEvent )
{
    int row = m_list->VirtualHitTest( aEvent.GetY() );

    if( row != wxNOT_FOUND )
    {
        m_list->SetSelection( row );
        accept();
    }
}


void COMMAND_PALETTE::onListMotion( wxMouseEvent& aEvent )
{
    int row = m_list->VirtualHitTest( aEvent.GetY() );

    if( row != wxNOT_FOUND && row != m_list->GetSelection() )
        m_list->SetSelection( row );

    aEvent.Skip();
}
