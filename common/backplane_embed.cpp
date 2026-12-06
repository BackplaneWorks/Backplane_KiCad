/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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

#include <backplane_embed.h>
#include <backplane_coedit.h>
#include <json_common.h>
#include <settings/json_settings.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <fmt/format.h>
#include <wx/thread.h>

#include <wx/app.h>
#include <wx/dialog.h>
#include <wx/evtloop.h>
#include <wx/frame.h>
#include <wx/log.h>
#include <wx/minifram.h>
#include <wx/toplevel.h>
#include <wx/filename.h>
#include <wx/time.h>
#include <wx/weakref.h>

#if defined( __unix__ ) || defined( __APPLE__ )
#include <signal.h>
#include <cerrno>
#elif defined( _WIN32 )
#include <wx/process.h>
#endif

#include <nng/nng.h>
#include <nng/protocol/reqrep0/rep.h>

#include <dialog_shim.h>
#include <kiplatform/embed.h>

#if defined( __WXOSX__ ) || defined( __WXMSW__ )
#include <widgets/ui_common.h>
#endif

#include <api/common/envelope.pb.h>
#include <api/backplane/embed.pb.h>
#include <backplane_embed_proto.h>


namespace
{
/// Event payloads for the host: see BACKPLANE_EMBED.md.
const char* const FOCUS_ATOM = "_BACKPLANE_FOCUS";
const char* const KEY_ATOM = "_BACKPLANE_KEY";
const int         FOCUS_WM_APP_OFFSET = 0x101;
const int         KEY_WM_APP_OFFSET = 0x102;

nng_socket  s_eventSocket = NNG_SOCKET_INITIALIZER;
std::string s_eventToken;


struct KEY_NAME
{
    const char* name;
    int         wxCode;
    long        keysym;
};

const KEY_NAME KEY_NAMES[] = {
    { "Tab", WXK_TAB, 0xff09 },           { "Esc", WXK_ESCAPE, 0xff1b },
    { "Escape", WXK_ESCAPE, 0xff1b },     { "Enter", WXK_RETURN, 0xff0d },
    { "Return", WXK_RETURN, 0xff0d },     { "Space", WXK_SPACE, 0x20 },
    { "Backspace", WXK_BACK, 0xff08 },    { "Delete", WXK_DELETE, 0xffff },
    { "Del", WXK_DELETE, 0xffff },        { "Insert", WXK_INSERT, 0xff63 },
    { "Home", WXK_HOME, 0xff50 },         { "End", WXK_END, 0xff57 },
    { "PageUp", WXK_PAGEUP, 0xff55 },     { "PageDown", WXK_PAGEDOWN, 0xff56 },
    { "Left", WXK_LEFT, 0xff51 },         { "Up", WXK_UP, 0xff52 },
    { "Right", WXK_RIGHT, 0xff53 },       { "Down", WXK_DOWN, 0xff54 },
};


long keysymFor( int aWxCode )
{
    for( const KEY_NAME& key : KEY_NAMES )
    {
        if( key.wxCode == aWxCode )
            return key.keysym;
    }

    if( aWxCode >= WXK_F1 && aWxCode <= WXK_F24 )
        return 0xffbe + ( aWxCode - WXK_F1 );

    if( aWxCode > 0x20 && aWxCode < 0x7f )
        return std::tolower( aWxCode );

    return 0;
}


long xModifiersFor( int aWxModifiers )
{
    long mask = 0;

    if( aWxModifiers & wxMOD_SHIFT )
        mask |= 1;          // ShiftMask

    if( aWxModifiers & wxMOD_CONTROL )
        mask |= 4;          // ControlMask

    if( aWxModifiers & wxMOD_ALT )
        mask |= 8;          // Mod1Mask

    if( aWxModifiers & wxMOD_META )
        mask |= 0x40;       // Mod4Mask

    return mask;
}


// wxMOD_RAW_CONTROL is the Control key itself: on macOS a separate bit (wxMOD_CONTROL is Cmd
// there), elsewhere the same as wxMOD_CONTROL
const int CHORD_MODIFIERS = wxMOD_CONTROL | wxMOD_RAW_CONTROL | wxMOD_SHIFT | wxMOD_ALT | wxMOD_META;
} // namespace


BACKPLANE_EMBED& BACKPLANE_EMBED::Get()
{
    // Never destroyed: frames and timers can outlive static destruction order.
    static BACKPLANE_EMBED* s_instance = new BACKPLANE_EMBED();
    return *s_instance;
}


BACKPLANE_EMBED::BACKPLANE_EMBED() :
        wxEvtHandler()
{
    m_pollTimer.SetOwner( this );
    m_parentTimer.SetOwner( this );
    Bind( wxEVT_TIMER, &BACKPLANE_EMBED::onPoll, this, m_pollTimer.GetId() );
    Bind( wxEVT_TIMER,
          [this]( wxTimerEvent& )
          {
              if( m_parentPid <= 0 )
                  return;

              bool gone = false;
#if defined( __unix__ ) || defined( __APPLE__ )
              gone = ::kill( static_cast<pid_t>( m_parentPid ), 0 ) == -1 && errno == ESRCH;
#elif defined( _WIN32 )
              gone = !wxProcess::Exists( static_cast<int>( m_parentPid ) );
#endif
              if( gone )
              {
                  m_parentTimer.Stop();
                  m_parentPid = 0;

                  if( m_onParentGone )
                      m_onParentGone();
              }
          },
          m_parentTimer.GetId() );

    SetReservedKeys( { "Ctrl+K", "Ctrl+J", "Ctrl+Tab", "Ctrl+Shift+Tab", "Ctrl+`" }, nullptr );
}


BACKPLANE_EMBED::~BACKPLANE_EMBED()
{
    StopEventServer();
}


bool BACKPLANE_EMBED::Enable( uint64_t aParent, uint64_t aToplevel )
{
    if( !KIPLATFORM::EMBED::Supported() )
        return false;

    KIPLATFORM::EMBED::HOOKS hooks;
    hooks.hostToplevel = [this]() { return Toplevel(); };
    hooks.isUnmanaged = [this]( uint64_t aWindow ) { return isUnmanaged( aWindow ); };
    hooks.dialog =
            [this]( uint64_t aWindow, bool aMapped, const wxString& aTitle )
            {
                noteDialog( aWindow, aMapped, aTitle );
            };
    hooks.detached =
            [this]()
            {
                m_parent = 0;
                PushEvent( EMBED_EVENT_TYPE::DETACHED, {} );
            };
    hooks.windowsLost =
            [this]()
            {
                m_parent = 0;

                // Pending changes go to the autosave now, so the restarted KiCad offers them back
                std::vector<FRAME_ENTRY> frames = m_frames;

                for( const FRAME_ENTRY& e : frames )
                {
                    if( e.ops.flushAutosave )
                        e.ops.flushAutosave();
                }

                // GTK and wx keep objects whose native windows the server has destroyed: any of
                // them can crash the next time it is touched, so the process ends here, before
                // the main loop reaches them.  Exit code 3 tells the host: windows lost, the
                // changes are in the autosave; restart KiCad and it offers them back.
                fprintf( stderr, "kicad embed: windows lost (the host destroyed KiCad's windows); "
                                 "autosave written, exiting with code 3\n" );
                fflush( nullptr );
                std::_Exit( 3 );
            };
    hooks.reparented =
            [this]( uint64_t aParent )
            {
                // The host moved the holder itself: same as an AttachToParent to that window.
                m_parent = aParent;
                PushEvent( EMBED_EVENT_TYPE::ATTACHED, {}, std::to_string( aParent ) );
            };

    hooks.focusBlocked =
            [this]( uint64_t aWindow, std::string& aWhy ) -> bool
            {
                if( !m_enabled )
                    return false;

                for( const FRAME_ENTRY& e : m_frames )
                {
                    if( e.window != aWindow )
                        continue;

                    if( m_prewarming.count( e.frame ) )
                    {
                        aWhy = "prewarming";
                        return true;
                    }

                    if( !KIPLATFORM::EMBED::IsMapped( e.frame ) )
                    {
                        aWhy = "not on screen";
                        return true;
                    }

                    return false;
                }

                return false;
            };
    hooks.buildingForPrewarm =
            [this]( uint64_t aWindow ) -> bool
            {
                if( !m_enabled )
                    return false;

                for( const FRAME_ENTRY& e : m_frames )
                {
                    if( e.window == aWindow )
                        return false;   // registered: focusBlocked decides
                }

                for( wxWindow* top : wxTopLevelWindows )
                {
                    if( KIPLATFORM::EMBED::WindowId( top ) != aWindow )
                        continue;

                    // Any unregistered, hidden frame (prewarm, Ctrl+E library editor, 3D viewer,
                    // simulator still in its constructor before registerFrame embeds it) must
                    // never steal focus or activation into a hidden window.  During a prewarm,
                    // keep blocking even if ShowWindow flipped IsShown() before registerFrame.
                    return wxDynamicCast( top, wxFrame ) && !wxDynamicCast( top, wxDialog )
                           && !wxDynamicCast( top, wxMiniFrame ) && top != m_manager
                           && ( !m_prewarmOpening.empty() || !top->IsShown() );
                }

                return false;
            };
    hooks.popupKey =
            [this]( int aKeyCode, int aModifiers, const std::function<void()>& aClosePopup ) -> bool
            {
                // A popup of an embedded frame (a menu, a combo box's list) holds the keyboard, so
                // FilterEvent never sees the key: a host-reserved chord would be lost to the menu.
                // Close the popup and hand the chord to the host.  Not over a modal dialog: a
                // dialog keeps every key.
                // The popup itself runs a nested event loop (wxGTK's PopupMenu), so only real
                // dialogs count here
                if( !m_enabled || ModalBlocker( false ) )
                    return false;

                // The frame the popup belongs to: the focused one, else (a menu may take the
                // frame's activation while it is up) any embedded frame on show
                const FRAME_ENTRY* focused = nullptr;

                for( const FRAME_ENTRY& e : m_frames )
                {
                    if( e.shown && ( !focused || ( e.focused && !focused->focused ) ) )
                        focused = &e;
                }

                if( !focused )
                    return false;

                int modifiers = aModifiers & CHORD_MODIFIERS;

                for( size_t ii = 0; ii < m_reserved.size(); ++ii )
                {
                    if( m_reserved[ii].keyCode != aKeyCode || m_reserved[ii].modifiers != modifiers )
                        continue;

                    aClosePopup();
                    postReservedKey( focused->window, ii, aKeyCode, modifiers );
                    TraceNote( "popup closed for reserved " + m_reserved[ii].text );
                    return true;
                }

                return false;
            };

    KIPLATFORM::EMBED::NoteMainThread();
    KIPLATFORM::EMBED::Install( hooks );

    m_holder = KIPLATFORM::EMBED::CreateHolder( aParent );

    if( !m_holder && aParent )
    {
        // The parent is unusable; start parked rather than fail, so the host can attach later.
        m_holder = KIPLATFORM::EMBED::CreateHolder( 0 );
        aParent = 0;
    }

    if( !m_holder )
        return false;

    m_enabled = true;

    // An embedded frame's geometry is the host pane's: never the person's KiCad's (#1185).
    JSON_SETTINGS::SetKeepWindowGeometry( true );

    m_parent = aParent;
    m_toplevel = aToplevel;
    m_pollTimer.Start( 250 );
    StartupMark( fmt::format( "embedded; holder created {}", aParent ? "in the host's window" : "parked" ) );

    // Co-editing (docs/backplane/coedit.md): the host hears every change and every notice.
    COEDIT::SetChangeListener(
            [this]( const COEDIT::CHANGE& aChange )
            {
                nlohmann::json j = { { "seq", aChange.seq },
                                     { "doc", aChange.doc },
                                     { "actor", aChange.actor },
                                     { "description", aChange.description },
                                     { "created", aChange.created },
                                     { "modified", aChange.modified },
                                     { "deleted", aChange.deleted },
                                     { "rebased", aChange.rebased },
                                     { "undo", aChange.undo } };
                PushEvent( EMBED_EVENT_TYPE::DOCUMENT_EDITED, EMBED_FRAME_INFO(), j.dump() );
            } );

    COEDIT::SetNoticeListener(
            [this]( const COEDIT::NOTICE& aNotice )
            {
                nlohmann::json j = { { "kind", aNotice.kind },
                                     { "actor", aNotice.actor },
                                     { "doc", aNotice.doc },
                                     { "details", nlohmann::json::parse( aNotice.json, nullptr,
                                                                         false ) } };
                PushEvent( EMBED_EVENT_TYPE::AGENT_NOTICE, EMBED_FRAME_INFO(), j.dump() );
            } );

    COEDIT::SetControlListener(
            [this]( const std::string& aActor, const std::string& aAction, const std::string& aText )
            {
                nlohmann::json j = { { "actor", aActor }, { "action", aAction }, { "text", aText } };
                PushEvent( EMBED_EVENT_TYPE::AGENT_CONTROL, EMBED_FRAME_INFO(), j.dump() );
            } );

    return true;
}


bool BACKPLANE_EMBED::Attach( uint64_t aParent, uint64_t aToplevel, double aScale )
{
    if( !m_enabled )
        return false;

    if( aToplevel )
        m_toplevel = aToplevel;

    if( aScale > 0 )
        m_scale = aScale;

    if( !KIPLATFORM::EMBED::AttachHolder( m_holder, aParent ) )
        return false;

    m_parent = aParent;
    return true;
}


bool BACKPLANE_EMBED::FrameHasKeyboard( wxFrame* aFrame ) const
{
    return m_enabled && aFrame && KIPLATFORM::EMBED::FrameIsKey( aFrame );
}


bool BACKPLANE_EMBED::WindowsGone() const
{
    return m_enabled && KIPLATFORM::EMBED::WindowsGone();
}


bool BACKPLANE_EMBED::CheckWindowsGone() const
{
    return m_enabled && KIPLATFORM::EMBED::CheckWindowsGone();
}


EMBED_FRAME_KIND BACKPLANE_EMBED::KindOf( FRAME_T aType )
{
    switch( aType )
    {
    case FRAME_PCB_EDITOR:       return EMBED_FRAME_KIND::PCB;
    case FRAME_SCH:              return EMBED_FRAME_KIND::SCH;
    case FRAME_SCH_SYMBOL_EDITOR: return EMBED_FRAME_KIND::SYMBOL_EDITOR;
    case FRAME_FOOTPRINT_EDITOR: return EMBED_FRAME_KIND::FOOTPRINT_EDITOR;
    case FRAME_PCB_DISPLAY3D:    return EMBED_FRAME_KIND::PCB_3D;
    case FRAME_GERBER:           return EMBED_FRAME_KIND::GERBVIEW;
    case FRAME_SIMULATOR:        return EMBED_FRAME_KIND::SIMULATOR;
    default:                     return EMBED_FRAME_KIND::OTHER;
    }
}


BACKPLANE_EMBED::FRAME_ENTRY* BACKPLANE_EMBED::entry( const wxFrame* aFrame )
{
    for( FRAME_ENTRY& e : m_frames )
    {
        if( e.frame == aFrame )
            return &e;
    }

    return nullptr;
}


const BACKPLANE_EMBED::FRAME_ENTRY* BACKPLANE_EMBED::entry( const wxFrame* aFrame ) const
{
    for( const FRAME_ENTRY& e : m_frames )
    {
        if( e.frame == aFrame )
            return &e;
    }

    return nullptr;
}


bool BACKPLANE_EMBED::IsEmbedded( const wxFrame* aFrame ) const
{
    return m_enabled && entry( aFrame ) != nullptr;
}


void BACKPLANE_EMBED::ParkWindow( wxWindow* aWindow )
{
    if( m_enabled && aWindow )
    {
        if( uint64_t window = KIPLATFORM::EMBED::PrepareFrame( aWindow, m_holder ) )
            m_parked.insert( window );
    }
}


bool BACKPLANE_EMBED::isUnmanaged( uint64_t aWindow ) const
{
    if( !aWindow )
        return false;

    if( m_parked.count( aWindow ) )
        return true;

    for( const FRAME_ENTRY& e : m_frames )
    {
        if( e.window == aWindow )
            return true;
    }

    return m_manager && KIPLATFORM::EMBED::WindowId( m_manager ) == aWindow;
}


BACKPLANE_EMBED::MODAL_TITLE_SCOPE::MODAL_TITLE_SCOPE( const wxString& aTitle )
{
    BACKPLANE_EMBED&            embed = BACKPLANE_EMBED::Get();
    std::lock_guard<std::mutex> lock( embed.m_modalTitleMutex );
    m_previous = embed.m_modalTitleFallback;
    embed.m_modalTitleFallback = aTitle;
}


BACKPLANE_EMBED::MODAL_TITLE_SCOPE::~MODAL_TITLE_SCOPE()
{
    BACKPLANE_EMBED&            embed = BACKPLANE_EMBED::Get();
    std::lock_guard<std::mutex> lock( embed.m_modalTitleMutex );
    embed.m_modalTitleFallback = m_previous;
}


wxString BACKPLANE_EMBED::modalTitleFallback() const
{
    std::lock_guard<std::mutex> lock( m_modalTitleMutex );
    return m_modalTitleFallback.Clone();
}


void BACKPLANE_EMBED::noteDialog( uint64_t aWindow, bool aMapped, const wxString& aTitle )
{
    if( aMapped )
    {
        if( m_openDialogs.count( aWindow ) )
            return;

        // An untitled native modal (macOS NSAlert) takes the title its caller gave it
        wxString title = aTitle.IsEmpty() ? modalTitleFallback() : aTitle;
        m_openDialogs[aWindow] = title;
        PushEvent( EMBED_EVENT_TYPE::DIALOG_OPENED, {}, title.ToStdString( wxConvUTF8 ) );
    }
    else
    {
        auto it = m_openDialogs.find( aWindow );

        if( it == m_openDialogs.end() )
            return;

        wxString title = aTitle.IsEmpty() ? it->second : aTitle;
        m_openDialogs.erase( it );
        PushEvent( EMBED_EVENT_TYPE::DIALOG_CLOSED, {}, title.ToStdString( wxConvUTF8 ) );
    }
}


EMBED_FRAME_INFO BACKPLANE_EMBED::info( const FRAME_ENTRY& aEntry ) const
{
    EMBED_FRAME_INFO result;
    result.kind = aEntry.kind;
    result.window = aEntry.window;
    result.minWidth = aEntry.minWidth;
    result.minHeight = aEntry.minHeight;
    result.frameName = aEntry.frame->GetName();
    result.title = aEntry.frame->GetTitle();
    // A frame being prewarmed off-screen is shown to the toolkit, not to anyone
    result.shown = aEntry.frame->IsShown() && KIPLATFORM::EMBED::IsMapped( aEntry.frame )
                   && !m_prewarming.count( aEntry.frame );
    result.focused = result.shown && KIPLATFORM::EMBED::HasFocus( aEntry.frame );
    result.realized = aEntry.frame->IsShown() && !m_prewarming.count( aEntry.frame );

    if( aEntry.ops.document )
        result.document = aEntry.ops.document();

    if( aEntry.ops.modified )
        result.modified = aEntry.ops.modified();

    if( aEntry.ops.libId )
        result.libId = aEntry.ops.libId();

    if( aEntry.ops.files )
        result.files = aEntry.ops.files();

    if( aEntry.canvasInput.time_since_epoch().count() != 0 )
    {
        result.canvasInputAgoMs = static_cast<uint64_t>(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now() - aEntry.canvasInput ).count() );
    }

    if( aEntry.ops.toolBusy )
        result.toolBusy = aEntry.ops.toolBusy( result.toolName );

    return result;
}


void BACKPLANE_EMBED::noteCanvasInput( wxEvent& aEvent, wxEventType aType )
{
    bool button = aType == wxEVT_LEFT_DOWN || aType == wxEVT_LEFT_UP || aType == wxEVT_RIGHT_DOWN
                  || aType == wxEVT_RIGHT_UP || aType == wxEVT_MIDDLE_DOWN || aType == wxEVT_MIDDLE_UP
                  || aType == wxEVT_AUX1_DOWN || aType == wxEVT_AUX1_UP || aType == wxEVT_AUX2_DOWN
                  || aType == wxEVT_AUX2_UP || aType == wxEVT_LEFT_DCLICK || aType == wxEVT_MIDDLE_DCLICK
                  || aType == wxEVT_RIGHT_DCLICK;
    bool wheel = aType == wxEVT_MOUSEWHEEL;
    bool drag = aType == wxEVT_MOTION && static_cast<wxMouseEvent&>( aEvent ).ButtonIsDown( wxMOUSE_BTN_ANY );
    bool key = aType == wxEVT_KEY_DOWN || aType == wxEVT_CHAR_HOOK;

    // Hovering is not input: it must not hold the host's checks back forever
    if( !button && !wheel && !drag && !key )
        return;

    wxWindow* window = wxDynamicCast( aEvent.GetEventObject(), wxWindow );

    if( !window )
        return;

    wxFrame* frame = wxDynamicCast( wxGetTopLevelParent( window ), wxFrame );

    if( !frame )
        return;

    FRAME_ENTRY* e = entry( frame );
    wxWindow*    canvas = e && e->ops.canvas ? e->ops.canvas() : nullptr;

    if( !canvas )
        return;

    for( wxWindow* w = window; w && w != frame; w = w->GetParent() )
    {
        if( w == canvas )
        {
            e->canvasInput = std::chrono::steady_clock::now();
            return;
        }
    }
}


std::optional<std::string> BACKPLANE_EMBED::CanvasInUse( wxFrame* aFrame, uint64_t aMinIdleMs,
                                                         wxFrame* aAlsoTool ) const
{
    if( !m_enabled || aMinIdleMs == 0 )
        return std::nullopt;

    auto describe = []( const FRAME_ENTRY& aEntry ) -> std::string
                    {
                        switch( aEntry.kind )
                        {
                        case EMBED_FRAME_KIND::PCB: return "the PCB editor";
                        case EMBED_FRAME_KIND::SCH: return "the schematic editor";
                        default: return aEntry.frame->GetName().ToStdString( wxConvUTF8 );
                        }
                    };

    const FRAME_ENTRY* checked = aFrame ? entry( aFrame ) : nullptr;

    if( checked )
    {
        EMBED_FRAME_INFO state = info( *checked );

        if( state.canvasInputAgoMs < aMinIdleMs || state.toolBusy )
        {
            std::string why = "canvas in use: " + describe( *checked );

            if( state.canvasInputAgoMs < aMinIdleMs )
                why += ", input " + std::to_string( state.canvasInputAgoMs ) + " ms ago";

            if( state.toolBusy )
                why += ", tool " + ( state.toolName.empty() ? std::string( "?" ) : state.toolName ) + " busy";

            return why;
        }
    }

    // One UI thread serves every editor: a check started while the person drags, wheels or types
    // on another embedded canvas (the schematic panned while the board's DRC and its parity run)
    // stalls that gesture just the same.
    for( const FRAME_ENTRY& e : m_frames )
    {
        if( &e == checked || !e.frame || e.canvasInput.time_since_epoch().count() == 0 )
            continue;

        uint64_t ago = static_cast<uint64_t>( std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - e.canvasInput ).count() );

        if( ago < aMinIdleMs )
            return "canvas in use: " + describe( e ) + ", input " + std::to_string( ago ) + " ms ago";
    }

    if( const FRAME_ENTRY* e = aAlsoTool ? entry( aAlsoTool ) : nullptr )
    {
        std::string name;

        if( e->ops.toolBusy && e->ops.toolBusy( name ) )
            return "canvas in use: " + describe( *e ) + ", tool " + ( name.empty() ? "?" : name ) + " busy";
    }

    return std::nullopt;
}


wxWindow* BACKPLANE_EMBED::Canvas( wxFrame* aFrame ) const
{
    const FRAME_ENTRY* e = aFrame ? entry( aFrame ) : nullptr;
    return e && e->ops.canvas ? e->ops.canvas() : nullptr;
}


EMBED_FRAME_INFO BACKPLANE_EMBED::Info( wxFrame* aFrame ) const
{
    if( const FRAME_ENTRY* e = entry( aFrame ) )
        return info( *e );

    return EMBED_FRAME_INFO();
}


std::vector<EMBED_FRAME_INFO> BACKPLANE_EMBED::AllInfo() const
{
    std::vector<EMBED_FRAME_INFO> result;

    for( const FRAME_ENTRY& e : m_frames )
        result.push_back( info( e ) );

    return result;
}


std::vector<wxFrame*> BACKPLANE_EMBED::Frames() const
{
    std::vector<wxFrame*> result;

    for( const FRAME_ENTRY& e : m_frames )
        result.push_back( e.frame );

    return result;
}


wxFrame* BACKPLANE_EMBED::FindFrame( EMBED_FRAME_KIND aKind, uint64_t aWindow ) const
{
    for( const FRAME_ENTRY& e : m_frames )
    {
        if( aWindow ? e.window == aWindow : e.kind == aKind )
            return e.frame;
    }

    return nullptr;
}


const EMBED_FRAME_OPS* BACKPLANE_EMBED::Ops( wxFrame* aFrame ) const
{
    const FRAME_ENTRY* e = entry( aFrame );
    return e ? &e->ops : nullptr;
}


void BACKPLANE_EMBED::SetManager( wxFrame* aManager, const EMBED_FRAME_OPS& aOps )
{
    m_manager = aManager;
    m_managerOps = aOps;
}


bool BACKPLANE_EMBED::registerFrame( wxFrame* aFrame, FRAME_T aType, const EMBED_FRAME_OPS& aOps )
{
    FRAME_ENTRY e;
    e.frame = aFrame;
    e.type = aType;
    e.kind = KindOf( aType );
    e.ops = aOps;

    // KiCad's minimum is reported to the host (which shows "too small" rather than clipping);
    // the window itself must follow whatever rectangle the host gives it.
    wxSize minSize = aFrame->GetMinSize();
    e.minWidth = std::max( 0, minSize.x );
    e.minHeight = std::max( 0, minSize.y );
    aFrame->SetMinSize( wxDefaultSize );
    aFrame->SetSizeHints( wxDefaultSize );

    e.window = KIPLATFORM::EMBED::PrepareFrame( aFrame, m_holder );

    if( !e.window )
        return false;

    aFrame->Bind( wxEVT_ACTIVATE,
                  [this, aFrame]( wxActivateEvent& aEvent )
                  {
                      onFrameActivate( aFrame, aEvent.GetActive() );
                      aEvent.Skip();
                  } );

    e.title = aFrame->GetTitle();
    e.document = aOps.document ? aOps.document() : wxString();
    e.modified = aOps.modified ? aOps.modified() : false;

    m_frames.push_back( e );

    if( e.ops.applyChrome )
        e.ops.applyChrome( m_chrome );

    PushEvent( EMBED_EVENT_TYPE::FRAME_OPENED, info( m_frames.back() ) );
    return true;
}


std::optional<bool> BACKPLANE_EMBED::OnFrameShow( wxFrame* aFrame, FRAME_T aType, bool aIsModal,
                                                  bool aShow, const EMBED_FRAME_OPS& aOps )
{
    if( !m_enabled || !aFrame )
        return std::nullopt;


    if( aType == KICAD_MAIN_FRAME_T )
    {
        // The project manager hosts the KIWAY but is never shown; the host does its job.
        if( aShow )
            return false;

        return std::nullopt;
    }

    // Modal frames (choosers) behave as dialogs: top-levels, transient for the host.
    if( aIsModal )
        return std::nullopt;

    FRAME_ENTRY* e = entry( aFrame );

    if( !e )
    {
        if( !aShow )
            return std::nullopt;

        if( !registerFrame( aFrame, aType, aOps ) )
        {
            // Never let it become a top-level by accident.
            wxLogTrace( wxS( "KICAD_EMBED" ), wxS( "could not embed frame %s" ),
                        aFrame->GetName() );
            return false;
        }

        e = entry( aFrame );
    }


    // On screen means shown and mapped: a prewarmed frame stays shown to the toolkit but is
    // unmapped natively, so KiCad's Show() on it is still a request for the host
    bool onScreen = aFrame->IsShown() && KIPLATFORM::EMBED::IsMapped( aFrame );

    if( aShow && !onScreen && m_prewarming.count( aFrame ) )
        return std::nullopt;   // the prewarm's own off-screen show

    if( aShow && !onScreen && m_showAllowed == 0 && ( m_reloading > 0 || m_quietShowRequests > 0 ) )
        return false;   // a reload or a prewarm re-shows its frame; the host's choice stands

    if( aShow && !onScreen && m_showAllowed == 0 )
    {
        // KiCad asked for a hidden frame (Edit Symbol, the 3D viewer, the second Show() of the
        // library editors...).  The host decides whether and where it appears.
        PushEvent( EMBED_EVENT_TYPE::SHOW_REQUESTED, info( *e ), COEDIT::CurrentActor() );
        editorRequested( *e );
        return false;
    }

    return std::nullopt;
}


void BACKPLANE_EMBED::editorRequested( const FRAME_ENTRY& aEntry )
{
    if( aEntry.kind != EMBED_FRAME_KIND::FOOTPRINT_EDITOR && aEntry.kind != EMBED_FRAME_KIND::SYMBOL_EDITOR )
        return;

    // One per request (KiCad may show and raise for the same one); the item is loaded once the
    // call that raised or showed the frame returns
    FRAME_ENTRY* pending = entry( aEntry.frame );

    if( !pending || pending->editorRequestPending )
        return;

    pending->editorRequestPending = true;
    wxWeakRef<wxFrame> weak( aEntry.frame );
    std::string        actor = COEDIT::CurrentActor();   // posted later, outside the request

    wxTheApp->CallAfter(
            [this, weak, actor]()
            {
                if( wxFrame* frame = weak.get() )
                {
                    if( FRAME_ENTRY* e = entry( frame ) )
                    {
                        e->editorRequestPending = false;
                        PushEvent( EMBED_EVENT_TYPE::EDITOR_REQUESTED, info( *e ), actor );
                    }
                }
            } );
}


bool BACKPLANE_EMBED::OnFrameRaise( wxFrame* aFrame, FRAME_T aType, bool aIsModal,
                                    const EMBED_FRAME_OPS& aOps )
{
    if( !m_enabled || !aFrame || aIsModal )
        return false;

    if( aType == KICAD_MAIN_FRAME_T )
        return true;

    // A raise maps the window (gtk_window_present), even before the frame's first Show() (KiCad
    // raises frames while loading their documents), which would make it a top-level.  Park it
    // first, and never let a raise undo the host's choice.
    FRAME_ENTRY* e = entry( aFrame );

    if( !e )
    {
        if( !registerFrame( aFrame, aType, aOps ) )
            return true;

        e = entry( aFrame );
    }

    // As in OnFrameShow: a prewarmed frame is shown to the toolkit but not on screen
    bool onScreen = aFrame->IsShown() && KIPLATFORM::EMBED::IsMapped( aFrame );

    if( m_prewarming.count( aFrame ) )
    {
        // its own off-screen paint: nobody asked
    }
    else if( !onScreen && m_showAllowed == 0 && m_quietShowRequests == 0 && m_reloading == 0 )
    {
        PushEvent( EMBED_EVENT_TYPE::SHOW_REQUESTED, info( *e ), COEDIT::CurrentActor() );
        editorRequested( *e );
    }
    else if( onScreen && m_showAllowed == 0 && m_quietShowRequests == 0 && m_reloading == 0 )
    {
        // Brought up again (Open Footprint on another footprint): the host shows its tab
        editorRequested( *e );
    }

    return true;
}


void BACKPLANE_EMBED::OnFrameDestroyed( wxFrame* aFrame )
{
    if( aFrame == m_manager )
    {
        m_manager = nullptr;
        m_managerOps = EMBED_FRAME_OPS();
    }

    auto it = std::find_if( m_frames.begin(), m_frames.end(),
                            [&]( const FRAME_ENTRY& e ) { return e.frame == aFrame; } );

    if( it == m_frames.end() )
        return;

    EMBED_FRAME_INFO closed;
    closed.kind = it->kind;
    closed.window = it->window;
    closed.title = it->title;
    closed.document = it->document;
    closed.frameName = aFrame->GetName();

    if( it->awaitDrawn )
        m_awaitingDrawn--;

    m_frames.erase( it );
    m_conflicts.erase( aFrame );
    m_prewarming.erase( aFrame );
    PushEvent( EMBED_EVENT_TYPE::FRAME_CLOSED, closed );
}


void BACKPLANE_EMBED::WithShowAllowed( const std::function<void()>& aFunc )
{
    ++m_showAllowed;

    try
    {
        aFunc();
    }
    catch( ... )
    {
        --m_showAllowed;
        throw;
    }

    --m_showAllowed;
}


bool BACKPLANE_EMBED::ShowEmbedded( wxFrame* aFrame, bool aShow )
{
    if( !IsEmbedded( aFrame ) )
        return false;

    TRACE_SCOPE trace( std::string( aShow ? "embed:show@" : "embed:hide@" )
                       + aFrame->GetName().ToStdString( wxConvUTF8 ) );

    if( static bool firstShow = true; aShow && firstShow )
    {
        firstShow = false;
        StartupMark( "first frame shown: " + aFrame->GetName().ToStdString( wxConvUTF8 ) );
    }

    if( aShow )
        EndPrewarm( aFrame );

    WithShowAllowed( [&]() { aFrame->Show( aShow ); } );

    // The host may have unmapped it itself (a local tab switch); wx still thinks it shown
    if( aShow )
        KIPLATFORM::EMBED::EnsureMapped( aFrame );

    // ET_FRAME_DRAWN follows its canvas's first redraw on screen (CanvasDrawn)
    if( FRAME_ENTRY* e = entry( aFrame ) )
    {
        if( aShow != e->awaitDrawn )
            m_awaitingDrawn += aShow ? 1 : -1;

        e->awaitDrawn = aShow;
        e->shownAt = std::chrono::steady_clock::now();
    }

    // A frame first laid out at another size (its default, or the parked holder's) and resized
    // natively while hidden can keep that layout: on Windows the canvas stayed a narrow column
    // with a toolbar mid-pane.  Lay it out again whenever it is shown at a new size; an
    // unchanged size (every later tab switch) costs nothing.
    if( FRAME_ENTRY* e = entry( aFrame ); aShow && e && aFrame->GetSize() != e->shownSize )
    {
        e->shownSize = aFrame->GetSize();
        aFrame->SendSizeEvent();
    }

    // Side panels for this width, before the first paint at it
    if( FRAME_ENTRY* e = entry( aFrame ); aShow && e && e->ops.autoPanels )
        e->ops.autoPanels();

    return true;
}


void BACKPLANE_EMBED::SetChrome( const EMBED_CHROME& aChrome )
{
    m_chrome = aChrome;

    for( FRAME_ENTRY& e : m_frames )
    {
        if( e.ops.applyChrome )
            e.ops.applyChrome( m_chrome );
    }
}


std::string BACKPLANE_EMBED::FormatChord( int aModifiers, int aKeyCode )
{
    std::string text;

    if( aModifiers & wxMOD_CONTROL )
        text += "Ctrl+";

    if( aModifiers & wxMOD_ALT )
        text += "Alt+";

    if( aModifiers & wxMOD_SHIFT )
        text += "Shift+";

    if( aModifiers & wxMOD_META )
        text += "Meta+";

    for( const KEY_NAME& key : KEY_NAMES )
    {
        if( key.wxCode == aKeyCode )
            return text + key.name;
    }

    if( aKeyCode >= WXK_F1 && aKeyCode <= WXK_F24 )
        return text + "F" + std::to_string( aKeyCode - WXK_F1 + 1 );

    return text + std::string( 1, static_cast<char>( aKeyCode ) );
}


bool BACKPLANE_EMBED::ParseChord( const std::string& aChord, int& aModifiers, int& aKeyCode )
{
    aModifiers = 0;
    aKeyCode = 0;

    std::vector<std::string> parts;
    size_t                   start = 0;

    // Split on '+', keeping a trailing "+" as the key in "Ctrl++".
    while( start < aChord.size() )
    {
        size_t plus = aChord.find( '+', start );

        if( plus == start && plus + 1 == aChord.size() )
        {
            parts.push_back( "+" );
            break;
        }

        if( plus == std::string::npos )
        {
            parts.push_back( aChord.substr( start ) );
            break;
        }

        parts.push_back( aChord.substr( start, plus - start ) );
        start = plus + 1;
    }

    if( parts.empty() )
        return false;

    auto lower = []( std::string s )
    {
        std::transform( s.begin(), s.end(), s.begin(),
                        []( unsigned char c ) { return std::tolower( c ); } );
        return s;
    };

    for( size_t ii = 0; ii + 1 < parts.size(); ++ii )
    {
        std::string mod = lower( parts[ii] );

        if( mod == "ctrl" || mod == "control" || mod == "cmd" )
            aModifiers |= wxMOD_CONTROL;
        else if( mod == "rawctrl" )
            aModifiers |= wxMOD_RAW_CONTROL;   // macOS: the Control key, not Cmd (embed-raw-ctrl)
        else if( mod == "shift" )
            aModifiers |= wxMOD_SHIFT;
        else if( mod == "alt" || mod == "option" )
            aModifiers |= wxMOD_ALT;
        else if( mod == "meta" || mod == "super" || mod == "win" )
            aModifiers |= wxMOD_META;
        else
            return false;
    }

    const std::string& key = parts.back();

    if( key.size() == 1 )
    {
        aKeyCode = std::toupper( static_cast<unsigned char>( key[0] ) );
        return aKeyCode > 0x20 && aKeyCode < 0x7f;
    }

    for( const KEY_NAME& name : KEY_NAMES )
    {
        if( lower( name.name ) == lower( key ) )
        {
            aKeyCode = name.wxCode;
            return true;
        }
    }

    if( key.size() >= 2 && ( key[0] == 'F' || key[0] == 'f' ) )
    {
        int n = std::atoi( key.c_str() + 1 );

        if( n >= 1 && n <= 24 )
        {
            aKeyCode = WXK_F1 + n - 1;
            return true;
        }
    }

    return false;
}


bool BACKPLANE_EMBED::SetReservedKeys( const std::vector<std::string>& aChords, wxString* aError )
{
    std::vector<CHORD> parsed;

    for( const std::string& text : aChords )
    {
        CHORD chord;

        if( !ParseChord( text, chord.modifiers, chord.keyCode ) )
        {
            if( aError )
                *aError = wxString::Format( wxS( "cannot parse key chord '%s'" ), text );

            return false;
        }

        chord.text = FormatChord( chord.modifiers, chord.keyCode );
        parsed.push_back( chord );
    }

    m_reserved = parsed;
    return true;
}


bool BACKPLANE_EMBED::SendCommentKey( const wxFrame* aFrame )
{
    if( !aFrame || !m_parent || !IsEmbedded( aFrame ) )
        return false;

    const FRAME_ENTRY* e = entry( aFrame );

#ifdef __WXOSX__
    // No container window to post to: an event (embed-reserved-key-event)
    PushReservedKey( e ? e->window : 0, static_cast<int>( COMMENT_KEY_INDEX ), ';', 0, std::string() );
#else
    long data[5] = { static_cast<long>( e ? e->window : 0 ), keysymFor( ';' ), 0, COMMENT_KEY_INDEX, 1 };
    KIPLATFORM::EMBED::SendHostMessage( m_parent, KEY_ATOM, KEY_WM_APP_OFFSET, data );
#endif
    return true;
}


std::vector<std::string> BACKPLANE_EMBED::ReservedKeys() const
{
    std::vector<std::string> result;

    for( const CHORD& chord : m_reserved )
        result.push_back( chord.text );

    return result;
}


void BACKPLANE_EMBED::postReservedKey( uint64_t aWindow, size_t aIndex, int aKeyCode, int aModifiers )
{
#ifdef __WXOSX__
    // KiCad, the active app, consents and brings the host forward for the person's chord (#1399)
    KIPLATFORM::EMBED::YieldActivationToHost( aKeyCode, aModifiers );
    PushReservedKey( aWindow, static_cast<int>( aIndex ), aKeyCode, aModifiers,
                     aIndex < m_reserved.size() ? m_reserved[aIndex].text : std::string() );
    return;
#endif

    long data[5] = { static_cast<long>( aWindow ), keysymFor( aKeyCode ), xModifiersFor( aModifiers ),
                     static_cast<long>( aIndex ), 1 };
    KIPLATFORM::EMBED::SendHostMessage( m_parent, KEY_ATOM, KEY_WM_APP_OFFSET, data );
}


void BACKPLANE_EMBED::sendFocusMessage( wxFrame* aFrame )
{
#ifdef __WXOSX__
    // No container window to post _BACKPLANE_FOCUS to: ET_FOCUS_IN covers it
    return;
#endif

    const FRAME_ENTRY* e = entry( aFrame );

    if( !e )
        return;

    long data[5] = { static_cast<long>( e->window ), 1, static_cast<long>( e->kind ), 0, 0 };
    KIPLATFORM::EMBED::SendHostMessage( m_parent, FOCUS_ATOM, FOCUS_WM_APP_OFFSET, data );
}


void BACKPLANE_EMBED::onFrameActivate( wxFrame* aFrame, bool aActive )
{
    FRAME_ENTRY* e = entry( aFrame );

    if( !e || e->focused == aActive )
        return;

    e->focused = aActive;
    PushEvent( aActive ? EMBED_EVENT_TYPE::FOCUS_IN : EMBED_EVENT_TYPE::FOCUS_OUT, info( *e ) );
}


int BACKPLANE_EMBED::FilterEvent( wxEvent& aEvent )
{
    wxEventType type = aEvent.GetEventType();

    if( m_traceFile )
    {
        const char* name = nullptr;

        if( type == wxEVT_PAINT ) name = "paint";
        else if( type == wxEVT_SIZE ) name = "size";
        else if( type == wxEVT_TIMER ) name = "timer";
        else if( type == wxEVT_IDLE ) name = "idle";
        else if( type == wxEVT_SHOW ) name = "show";
        else if( type == wxEVT_ACTIVATE ) name = "activate";
        else if( type == wxEVT_CHAR_HOOK || type == wxEVT_KEY_DOWN ) name = "key";
        else if( type == wxEVT_LEFT_DOWN || type == wxEVT_RIGHT_DOWN || type == wxEVT_MIDDLE_DOWN ) name = "click";
        else if( type == wxEVT_MOTION ) name = "motion";
        else if( type == wxEVT_MOUSEWHEEL ) name = "wheel";
        else if( type == wxEVT_MENU || type == wxEVT_TOOL ) name = "command";
        else if( type == wxEVT_UPDATE_UI ) name = "update_ui";
        else if( type == wxEVT_SYS_COLOUR_CHANGED ) name = "colours";

        static std::string other;

        if( !name && type != wxEVT_ENTER_WINDOW && type != wxEVT_LEAVE_WINDOW )
        {
            other = "ev" + std::to_string( static_cast<int>( type ) ) + ":"
                    + wxString( aEvent.GetClassInfo() ? aEvent.GetClassInfo()->GetClassName()
                                                      : wxT( "?" ) ).ToStdString();
            name = other.c_str();
        }

        if( name )
        {
            wxObject* object = aEvent.GetEventObject();
            wxWindow* window = wxDynamicCast( object, wxWindow );
            wxWindow* top = window ? wxGetTopLevelParent( window ) : nullptr;
            std::string where = top ? top->GetName().ToStdString( wxConvUTF8 ) : std::string();
            std::string what( name );

            // Which window resized or appeared: a layout change behind a redraw storm
            if( window && ( type == wxEVT_SIZE || type == wxEVT_SHOW || type == wxEVT_PAINT ) )
                what += ":" + wxString( window->GetClassInfo()->GetClassName() ).ToStdString().substr( 0, 40 );

            TraceNote( where.empty() ? what : what + "@" + where );
        }
    }

    if( !m_enabled )
        return -1;

    noteCanvasInput( aEvent, type );

#ifdef __WXMSW__
    // A wx dialog shown or hidden (DIALOG_SHIM, KIDIALOG): the same ET_DIALOG_OPENED/CLOSED the
    // toolkit hook gives on Linux, so the host can name what holds KiCad up.  Native modals (the
    // TaskDialog message boxes, file dialogs) come from the port's CBT hook.  Keyed by HWND, so a
    // dialog both paths see is said once.
    if( type == wxEVT_SHOW || type == wxEVT_DESTROY )
    {
        if( wxDialog* dialog = wxDynamicCast( aEvent.GetEventObject(), wxDialog ) )
        {
            bool shown = type == wxEVT_SHOW && static_cast<wxShowEvent&>( aEvent ).IsShown();

            if( uint64_t id = KIPLATFORM::EMBED::WindowId( dialog ) )
                noteDialog( id, shown, dialog->GetTitle() );
        }

        return -1;
    }
#endif

    bool buttonDown = type == wxEVT_LEFT_DOWN || type == wxEVT_RIGHT_DOWN
                      || type == wxEVT_MIDDLE_DOWN || type == wxEVT_AUX1_DOWN
                      || type == wxEVT_AUX2_DOWN;

    bool key = type == wxEVT_CHAR_HOOK || type == wxEVT_KEY_DOWN || type == wxEVT_CHAR;

    if( !buttonDown && !key )
        return -1;

    wxWindow* window = wxDynamicCast( aEvent.GetEventObject(), wxWindow );

    if( !window )
        return -1;

    // Dialogs keep every key and click; only frames in the holder are handled here.
    wxFrame* frame = wxDynamicCast( wxGetTopLevelParent( window ), wxFrame );

    if( !frame || !IsEmbedded( frame ) )
        return -1;

    if( buttonDown )
    {
        // No window manager hands an embedded frame the keyboard on a click, so take it.  The
        // click itself still goes to KiCad.
        bool hasFocus = KIPLATFORM::EMBED::HasFocus( frame );
        KIPLATFORM::EMBED::TraceClick( frame, hasFocus );   // #1198 diagnosis: trace only

        if( !hasFocus )
        {
            KIPLATFORM::EMBED::TakeFocusForClick( frame, window );
            sendFocusMessage( frame );
        }

        // And to the canvas clicked, inside the frame: KiCad's hotkeys are served by the canvas's
        // tool dispatcher.  With the keyboard left on the frame only menu accelerators act, and an
        // accelerator whose item was last updated insensitive (Redo after the undo that enabled
        // it) does nothing.
        const FRAME_ENTRY* fe = entry( frame );
        wxWindow*          canvas = fe && fe->ops.canvas ? fe->ops.canvas() : nullptr;

        for( wxWindow* w = window; canvas && w && w != frame; w = w->GetParent() )
        {
            if( w == canvas )
            {
#ifdef __WXMSW__
                // The keyboard lives on the GAL's own window, a wxGLCanvas child of the draw
                // panel (OPENGL_GAL).  Focus already there, or anywhere inside the panel, stays:
                // moving it to the panel took it off the GL canvas, and wxMSW passed it on to a
                // button, so no hotkey fired after the first click (Carbon, batch 12).  Otherwise
                // it goes to the window clicked, the GL canvas.
                wxWindow* focus = wxWindow::FindFocus();

                if( focus != canvas && !( focus && canvas->IsDescendant( focus ) ) )
                {
                    wxWindow* target = window->AcceptsFocus() ? window : canvas;
                    target->SetFocus();
                }
#else
                if( wxWindow::FindFocus() != canvas )
                    canvas->SetFocus();
#endif

                break;
            }
        }

        // Once KiCad has handled the click, nothing may leave the frame holding the mouse
        // (Windows: the next right click then never reaches the canvas)
        wxWeakRef<wxFrame> weak( frame );
        wxTheApp->CallAfter(
                [weak]()
                {
                    if( wxFrame* f = weak.get() )
                        KIPLATFORM::EMBED::ReleaseStrayCapture( f );
                } );

        return -1;
    }

    wxKeyEvent& keyEvent = static_cast<wxKeyEvent&>( aEvent );
    int         modifiers = keyEvent.GetModifiers() & CHORD_MODIFIERS;
    int         code = keyEvent.GetKeyCode();

    // A Ctrl+letter wxEVT_CHAR carries the control character.
    if( type == wxEVT_CHAR && ( modifiers & wxMOD_CONTROL ) && code > 0 && code < 27 )
        code += 'A' - 1;

    if( code > 0 && code < 0x80 )
        code = std::toupper( code );

    for( size_t ii = 0; ii < m_reserved.size(); ++ii )
    {
        const CHORD& chord = m_reserved[ii];

        if( chord.keyCode != code || chord.modifiers != modifiers )
            continue;

        // wxEVT_CHAR_HOOK comes first; once it is consumed no KEY_DOWN/CHAR follows, but
        // swallow those too in case a platform sends them.
        if( type == wxEVT_CHAR_HOOK )
        {
            const FRAME_ENTRY* e = entry( frame );
            postReservedKey( e ? e->window : 0, ii, code, modifiers );
        }

        return wxEventFilter::Event_Processed;
    }

#ifdef __WXOSX__
    // Cmd+O would open another document inside the embedded editor (its hotkey, now that Cmd
    // chords reach the canvas): the host owns which document is open, so the key does nothing,
    // as Cmd+Q does (EDA_BASE_FRAME::OnCharHook).
    if( type == wxEVT_CHAR_HOOK && code == 'O' && modifiers == wxMOD_CONTROL )
        return wxEventFilter::Event_Processed;

    // Cmd+W closes the embedded editor (the decided behaviour; the pane follows to View) through
    // the frame's own File > Close, before any hotkey: on a Mac, AppKit gives the menu's key
    // equivalents first claim, so stock KiCad never let a canvas hotkey (the router's Ctrl+W
    // corner mode) take it.  The save prompt and ET_FRAME_CLOSED follow; a text field keeps it.
    if( type == wxEVT_CHAR_HOOK && code == 'W' && modifiers == wxMOD_CONTROL
        && !KIUI::IsInputControlFocused( window ) && frame->ProcessCommand( wxID_CLOSE ) )
    {
        return wxEventFilter::Event_Processed;
    }

    // On a Mac, Backspace (the key marked delete) deletes the selection: stock KiCad gets that
    // from Edit > Delete, whose Del accelerator AppKit puts on that key, ahead of any hotkey.  An
    // embedded frame has no menu bar of its own (the port hands the key to wx before AppKit's
    // menus see it), so it runs Delete here, as that menu item would.  While an interactive tool
    // is running (drawing a shape, routing) the key goes on to the tool's hotkeys as before, so
    // Backspace still takes back a point or a segment; a text field gets it as text.
    if( type == wxEVT_CHAR_HOOK && code == WXK_BACK && modifiers == 0
        && !KIUI::IsInputControlFocused( window ) )
    {
        const FRAME_ENTRY* e = entry( frame );

        if( e && e->ops.busy && !e->ops.busy() && e->ops.runAction
            && e->ops.runAction( "common.Interactive.delete" ) )
        {
            return wxEventFilter::Event_Processed;
        }
    }
#endif

#ifdef __WXMSW__
    // Ctrl+W closes the embedded editor, as on Linux and macOS.  Stock KiCad on Windows gives
    // File > Close no accelerator (ACTION_MENU::AddClose; Ctrl+F4 is the platform's), so the key
    // did nothing.  It runs the frame's own File > Close item, as the menu would: the save
    // prompt and ET_FRAME_CLOSED follow.  A text field keeps the key.
    if( type == wxEVT_CHAR_HOOK && code == 'W' && modifiers == wxMOD_CONTROL
        && !KIUI::IsInputControlFocused( window ) && frame->ProcessCommand( wxID_CLOSE ) )
    {
        return wxEventFilter::Event_Processed;
    }
#endif

    return -1;
}


std::optional<wxString> BACKPLANE_EMBED::ModalBlocker( bool aNestedLoops )
{
    if( !wxTheApp )
        return std::nullopt;

    for( wxWindow* window : wxTopLevelWindows )
    {
        if( !window->IsShown() )
            continue;

        if( DIALOG_SHIM* shim = dynamic_cast<DIALOG_SHIM*>( window ) )
        {
            if( shim->IsQuasiModal() || shim->IsModal() )
                return shim->GetTitle();
        }
        else if( wxDialog* dialog = dynamic_cast<wxDialog*>( window ) )
        {
            if( dialog->IsModal() )
                return dialog->GetTitle();
        }
    }

    wxString nativeTitle;

    if( KIPLATFORM::EMBED::NativeModalTitle( nativeTitle ) )
    {
        if( nativeTitle.IsEmpty() )
            nativeTitle = Get().modalTitleFallback();

        return nativeTitle;
    }

    if( !aNestedLoops )
        return std::nullopt;

    // A modal frame (a chooser) runs its own event loop.
    wxEventLoopBase* active = wxEventLoopBase::GetActive();
    wxEventLoopBase* main = wxTheApp->GetMainLoop();

    if( active && main && active != main )
    {
        const BACKPLANE_EMBED& embed = Get();

        for( wxWindow* window : wxTopLevelWindows )
        {
            wxFrame*          frame = wxDynamicCast( window, wxFrame );
            wxTopLevelWindow* top = wxDynamicCast( window, wxTopLevelWindow );

            if( top && window->IsShown() && !( frame && embed.IsEmbedded( frame ) ) )
                return top->GetTitle();
        }

        return wxString( wxS( "a modal window" ) );
    }

    return std::nullopt;
}


void BACKPLANE_EMBED::onPoll( wxTimerEvent& )
{
    TRACE_SCOPE trace( "embed:poll", 1.0 );

    pollFiles();

    for( FRAME_ENTRY& e : m_frames )
    {
        wxString title = e.frame->GetTitle();
        wxString document = e.ops.document ? e.ops.document() : wxString();
        bool     modified = e.ops.modified ? e.ops.modified() : false;
        // A frame being prewarmed off-screen is not shown to anyone
        if( m_prewarming.count( e.frame ) )
            continue;

        bool     shown = e.frame->IsShown() && KIPLATFORM::EMBED::IsMapped( e.frame );

        // A capture the frame itself kept after a click (Windows) is let go within a poll
        if( shown )
            KIPLATFORM::EMBED::ReleaseStrayCapture( e.frame );

        if( shown != e.shown )
        {
            e.shown = shown;
            PushEvent( shown ? EMBED_EVENT_TYPE::FRAME_SHOWN : EMBED_EVENT_TYPE::FRAME_HIDDEN,
                       info( e ) );
        }

        if( shown && e.ops.autoPanels )
            e.ops.autoPanels();

        if( title != e.title )
        {
            e.title = title;
            PushEvent( EMBED_EVENT_TYPE::TITLE_CHANGED, info( e ) );
        }

        if( document != e.document )
        {
            e.document = document;
            PushEvent( EMBED_EVENT_TYPE::DOCUMENT_CHANGED, info( e ) );
        }

        if( modified != e.modified )
        {
            e.modified = modified;
            PushEvent( EMBED_EVENT_TYPE::MODIFIED_CHANGED, info( e ) );
        }
    }
}


void BACKPLANE_EMBED::PushEvent( EMBED_EVENT_TYPE aType, const EMBED_FRAME_INFO& aFrame,
                                 const std::string& aDetail )
{
    {
        std::lock_guard<std::mutex> lock( m_eventMutex );

        EMBED_EVENT event;
        event.seq = m_nextSeq++;
        event.type = aType;
        event.frame = aFrame;
        event.detail = aDetail;
        m_events.push_back( event );

        while( m_events.size() > MAX_EVENTS )
            m_events.pop_front();
    }

    m_eventCv.notify_all();
}


void BACKPLANE_EMBED::PushReservedKey( uint64_t aWindow, int aIndex, int aKeyCode, int aModifiers,
                                       const std::string& aChord )
{
    {
        std::lock_guard<std::mutex> lock( m_eventMutex );

        EMBED_EVENT event;
        event.seq = m_nextSeq++;
        event.type = EMBED_EVENT_TYPE::RESERVED_KEY;
        event.keyIndex = aIndex;
        event.keyCode = aKeyCode;
        event.keyModifiers = aModifiers;
        event.keyWindow = aWindow;
        event.keyChord = aChord;

        for( const FRAME_ENTRY& e : m_frames )
        {
            if( e.window == aWindow )
                event.frame = info( e );
        }

        m_events.push_back( event );

        while( m_events.size() > MAX_EVENTS )
            m_events.pop_front();
    }

    m_eventCv.notify_all();
}


void BACKPLANE_EMBED::NotifyQuit()
{
    if( m_quitNotified )
        return;

    m_quitNotified = true;
    PushEvent( EMBED_EVENT_TYPE::QUIT_REQUESTED, {}, m_hostClosing ? "host" : "" );
}


uint64_t BACKPLANE_EMBED::NextEvents( uint64_t aSince, int aWaitMs, size_t aMax,
                                      std::vector<EMBED_EVENT>& aEvents, bool& aLost )
{
    m_lastPollMs.store( std::chrono::duration_cast<std::chrono::milliseconds>(
                                std::chrono::steady_clock::now().time_since_epoch() )
                                .count() );

    std::unique_lock<std::mutex> lock( m_eventMutex );

    auto ready = [&]()
    {
        return m_eventShutdown.load() || ( !m_events.empty() && m_events.back().seq > aSince );
    };

    if( aWaitMs > 0 && !ready() )
        m_eventCv.wait_for( lock, std::chrono::milliseconds( std::min( aWaitMs, 60000 ) ), ready );

    aLost = !m_events.empty() && m_events.front().seq > aSince + 1;

    uint64_t next = aSince;

    for( const EMBED_EVENT& event : m_events )
    {
        if( event.seq <= aSince )
            continue;

        if( aEvents.size() >= aMax )
            break;

        aEvents.push_back( event );
        next = event.seq;
    }

    if( aEvents.empty() && !m_events.empty() && aSince > m_events.back().seq )
        next = m_events.back().seq;    // a stale `since` from an earlier process

    return next;
}


void BACKPLANE_EMBED::WatchParentPid( long long aPid, std::function<void()> aOnGone )
{
    m_parentPid = aPid;
    m_onParentGone = std::move( aOnGone );

    if( aPid > 0 )
        m_parentTimer.Start( 500 );
    else
        m_parentTimer.Stop();
}


bool BACKPLANE_EMBED::StartEventServer( const std::string& aUrl, const std::string& aToken )
{
    StopEventServer();
    s_eventToken = aToken;

    nng_socket socket;

    if( nng_rep0_open( &socket ) != 0 )
        return false;

    nng_listener listener;

    if( nng_listener_create( &listener, socket, aUrl.c_str() ) != 0 )
    {
        nng_close( socket );
        return false;
    }

    nng_socket_set_ms( socket, NNG_OPT_RECVTIMEO, 500 );
    nng_socket_set_ms( socket, NNG_OPT_SENDTIMEO, 500 );  // a reader gone quiet cannot hold the event thread (and its join at exit)

    if( nng_listener_start( listener, 0 ) != 0 )
    {
        nng_close( socket );
        return false;
    }

    s_eventSocket = socket;
    m_eventUrl = aUrl;
    m_eventShutdown.store( false );
    m_eventThread = std::thread( [this]() { eventServerThread(); } );
    return true;
}


void BACKPLANE_EMBED::StopEventServer()
{
    if( !m_eventThread.joinable() )
        return;

    // the flag under the waiters' own lock (NextEvents tests it under m_eventMutex), then the wake-up: stored outside the lock, a waiter
    // between its test and its wait missed the notify and slept out its wait_for (up to 60 s) before the join could end
    {
        std::lock_guard<std::mutex> lock( m_eventMutex );
        m_eventShutdown.store( true );
    }

    m_eventCv.notify_all();
    m_eventThread.join();
    nng_close( s_eventSocket );
    s_eventSocket = NNG_SOCKET_INITIALIZER;
}


void BACKPLANE_EMBED::eventServerThread()
{
    using namespace kiapi::common;

    while( !m_eventShutdown.load() )
    {
        char*  buf = nullptr;
        size_t size = 0;
        int    ret = nng_recv( s_eventSocket, &buf, &size, NNG_FLAG_ALLOC );

        if( ret == NNG_ETIMEDOUT )
            continue;

        if( ret != 0 )
            break;

        ApiRequest request;
        bool       parsed = request.ParseFromArray( buf, static_cast<int>( size ) );
        nng_free( buf, size );

        ApiResponse response;
        response.mutable_header()->set_kicad_token( s_eventToken );

        kiapi::backplane::embed::NextEvents      poll;
        kiapi::backplane::embed::CancelProgress  cancel;
        kiapi::backplane::embed::SetHostGeometry geometry;

        if( !parsed )
        {
            response.mutable_status()->set_status( ApiStatusCode::AS_BAD_REQUEST );
            response.mutable_status()->set_error_message( "request could not be parsed" );
        }
        else if( request.message().UnpackTo( &cancel ) )
        {
            // Also here: a job started by an API request (a ShowFrame that loads a board) keeps
            // the main socket waiting for that request's reply, so a cancel can only come here.
            if( RequestCancel( cancel.id() ) )
            {
                kiapi::backplane::embed::CancelProgressResponse reply;
                reply.set_cancelling( true );
                response.mutable_status()->set_status( ApiStatusCode::AS_OK );
                response.mutable_message()->PackFrom( reply );
            }
            else
            {
                response.mutable_status()->set_status( ApiStatusCode::AS_BAD_REQUEST );
                response.mutable_status()->set_error_message(
                        "no running cancellable job with that id" );
            }
        }
        else if( request.message().UnpackTo( &geometry ) )
        {
            // Not on this thread: windows are the UI thread's.  Replied at once; the move runs at
            // the UI thread's next event (a busy UI thread still delays it)
            SetHostGeometryLater( geometry.x(), geometry.y(), geometry.width(), geometry.height(),
                                  geometry.visible(), geometry.raise() );
            response.mutable_status()->set_status( ApiStatusCode::AS_OK );
            response.mutable_message()->PackFrom( kiapi::backplane::embed::SetHostGeometryResponse() );
        }
        else if( !request.message().UnpackTo( &poll ) )
        {
            response.mutable_status()->set_status( ApiStatusCode::AS_UNHANDLED );
            response.mutable_status()->set_error_message(
                    "this socket serves only kiapi.backplane.embed.NextEvents, CancelProgress and "
                    "SetHostGeometry" );
        }
        else
        {
            std::vector<EMBED_EVENT> events;
            bool                     lost = false;
            size_t max = poll.max() > 0 ? static_cast<size_t>( poll.max() ) : 256;
            uint64_t next = NextEvents( poll.since(), poll.wait_ms(), max, events, lost );

            kiapi::backplane::embed::NextEventsResponse reply;
            reply.set_next( next );
            reply.set_lost( lost );

            for( const EMBED_EVENT& event : events )
            {
                FillEmbedEvent( reply.add_events(), event );
            }

            response.mutable_status()->set_status( ApiStatusCode::AS_OK );
            response.mutable_message()->PackFrom( reply );
        }

        std::string out = response.SerializeAsString();

        if( m_eventShutdown.load() )
            break;

        nng_send( s_eventSocket, out.data(), out.size(), 0 );
    }
}


// ---- bp.9: theme ---------------------------------------------------------------------------

const wxString BACKPLANE_EMBED::COLOR_THEME_DARK = wxS( "_builtin_backplane_dark" );


wxString BACKPLANE_EMBED::ColorThemeOverride() const
{
    if( !m_colorThemeOverride.IsEmpty() )
        return m_colorThemeOverride;

    switch( m_theme )
    {
    case EMBED_THEME::LIGHT_MODE: return wxS( "_builtin_default" );
    case EMBED_THEME::DARK_MODE:  return COLOR_THEME_DARK;
    default:                 return wxEmptyString;
    }
}


void BACKPLANE_EMBED::SetTheme( EMBED_THEME aTheme, bool aRefresh, const wxString& aColorTheme )
{
    m_theme = aTheme;
    m_colorThemeOverride = aColorTheme;
    m_gtkDark = KIPLATFORM::EMBED::SetPreferDark( static_cast<int>( aTheme ) );

    if( !aRefresh )
        return;

    // Widgets drawn from wx's system colours repaint on this; GTK restyles native ones itself.
    for( wxWindow* window : wxTopLevelWindows )
    {
        wxSysColourChangedEvent event;
        event.SetEventObject( window );
        window->GetEventHandler()->ProcessEvent( event );
    }

    // Canvases reload their colour theme, toolbars their icons.
    for( wxFrame* frame : Frames() )
    {
        if( const EMBED_FRAME_OPS* ops = Ops( frame ); ops && ops->settingsChanged )
            ops->settingsChanged();
    }

    if( m_managerOps.settingsChanged )
        m_managerOps.settingsChanged();

    // Repaint what is on screen now, after the frames have taken the new colours (some of that
    // is deferred to the event loop).  GTK restyles and repaints mapped windows itself; on Windows
    // a frame the host keeps shown by its own map got no paint until its next show.
    if( wxTheApp )
    {
        wxTheApp->CallAfter(
                [this]()
                {
                    for( wxFrame* frame : Frames() )
                    {
                        if( frame->IsShown() && KIPLATFORM::EMBED::IsMapped( frame ) )
                        {
                            frame->Refresh();
                            frame->Update();
                        }
                    }
                } );
    }

    PushEvent( EMBED_EVENT_TYPE::THEME_CHANGED, {},
               aTheme == EMBED_THEME::DARK_MODE ? "dark" : aTheme == EMBED_THEME::LIGHT_MODE ? "light" : "kicad" );
}


// ---- bp.9: selection -----------------------------------------------------------------------

void BACKPLANE_EMBED::SelectionChanged( wxFrame* aFrame, const EMBED_ITEM_NAMES& aSelection )
{
    if( !m_enabled || m_hostSelecting > 0 )
        return;

    const FRAME_ENTRY* e = entry( aFrame );

    if( !e )
        return;

    {
        std::lock_guard<std::mutex> lock( m_eventMutex );

        EMBED_EVENT event;
        event.seq = m_nextSeq++;
        event.type = EMBED_EVENT_TYPE::SELECTION_CHANGED;
        event.frame = info( *e );
        event.selection = aSelection;
        m_events.push_back( event );

        while( m_events.size() > MAX_EVENTS )
            m_events.pop_front();
    }

    m_eventCv.notify_all();
}


// ---- bp.9: reload on disk change -----------------------------------------------------------

namespace
{
wxString normalPath( const wxString& aPath )
{
    wxFileName fn( aPath );
    fn.MakeAbsolute();
    fn.Normalize( wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE );
    return fn.GetFullPath();
}


/// mtime, size: changes on every write and on an atomic rename-over.  Empty if missing.
std::string fileSignature( const wxString& aPath )
{
    std::error_code       ec;
    std::filesystem::path path( aPath.ToStdString( wxConvUTF8 ) );
    auto                  time = std::filesystem::last_write_time( path, ec );

    if( ec )
        return std::string();

    auto size = std::filesystem::file_size( path, ec );

    if( ec )
        return std::string();

    // libc++'s file_clock counts in __int128, which std::to_string has no overload for
    return std::to_string( static_cast<long long>( time.time_since_epoch().count() ) ) + ":" + std::to_string( size );
}


bool readFile( const wxString& aPath, std::string& aContent )
{
    std::ifstream in( aPath.ToStdString( wxConvUTF8 ), std::ios::binary );

    if( !in )
        return false;

    std::ostringstream buffer;
    buffer << in.rdbuf();
    aContent = buffer.str();
    return true;
}


/// A KiCad s-expression file that is complete: starts with '(' and its parentheses balance.
/// A writer still in the middle of the file fails this.
bool completeSexpr( const std::string& aText )
{
    size_t first = aText.find_first_not_of( " \t\r\n" );

    if( first == std::string::npos || aText[first] != '(' )
        return false;

    long depth = 0;
    bool inString = false;

    for( size_t ii = first; ii < aText.size(); ++ii )
    {
        char c = aText[ii];

        if( inString )
        {
            if( c == '\\' )
                ++ii;
            else if( c == '"' )
                inString = false;
        }
        else if( c == '"' )
        {
            inString = true;
        }
        else if( c == '(' )
        {
            ++depth;
        }
        else if( c == ')' )
        {
            if( --depth < 0 )
                return false;
        }
    }

    return depth == 0 && !inString;
}


std::string contentHash( const std::string& aContent )
{
    return std::to_string( std::hash<std::string>()( aContent ) ) + ":"
           + std::to_string( aContent.size() );
}
} // namespace


void BACKPLANE_EMBED::baseline( const wxString& aPath )
{
    TRACE_SCOPE trace( "embed:baseline", 0.5 );

    // Only the file's signature (a stat): reading and hashing it here would put the whole
    // file's I/O on the UI thread after every save.  With no hash, the next change of signature
    // counts as a change (a touch without new content reloads a clean document once).
    FILE_STATE& state = m_files[aPath];

    state.signature = fileSignature( aPath );
    state.hash.clear();
    state.pendingSig.clear();
    state.pendingSince = 0;
}


void BACKPLANE_EMBED::NoteWriting( const wxString& aPath )
{
    if( m_enabled )
        m_files[normalPath( aPath )].writing++;
}


void BACKPLANE_EMBED::NoteWritten( const wxString& aPath )
{
    if( !m_enabled )
        return;

    wxString    path = normalPath( aPath );
    FILE_STATE& state = m_files[path];

    if( state.writing > 0 )
        state.writing--;

    baseline( path );
}


wxFrame* BACKPLANE_EMBED::FindFrameByFile( const wxString& aPath ) const
{
    wxString path = normalPath( aPath );

    for( const FRAME_ENTRY& e : m_frames )
    {
        if( !e.ops.watchedFiles )
            continue;

        for( const wxString& file : e.ops.watchedFiles() )
        {
            if( normalPath( file ) == path )
                return e.frame;
        }
    }

    return nullptr;
}


void BACKPLANE_EMBED::pollFiles()
{
    if( m_reloading > 0 )
        return;

    long long now = wxGetUTCTimeMillis().GetValue();

    // Copy: a reload can open or close frames.
    std::vector<wxFrame*> frames = Frames();

    // Project settings and custom rules written by another process merge into the open editor
    // (not under a dialog, which may be editing them; its own save merges).
    if( !ModalBlocker() )
    {
        for( wxFrame* frame : frames )
        {
            if( const FRAME_ENTRY* e = entry( frame ); e && e->ops.syncSideFiles )
                e->ops.syncSideFiles();
        }
    }

    for( wxFrame* frame : frames )
    {
        const FRAME_ENTRY* e = entry( frame );

        if( !e || !e->ops.watchedFiles )
            continue;

        std::vector<wxString> files = e->ops.watchedFiles();

        for( const wxString& file : files )
        {
            if( file.IsEmpty() )
                continue;

            wxString path = normalPath( file );
            auto     it = m_files.find( path );

            if( it == m_files.end() )
            {
                baseline( path );   // first sight: what the frame loaded
                continue;
            }

            FILE_STATE& state = it->second;

            if( state.writing > 0 )
                continue;

            std::string signature = fileSignature( path );

            if( signature.empty() )
                continue;           // missing for a moment (a rename-over in progress)

            if( signature == state.signature )
            {
                state.pendingSig.clear();
                continue;
            }

            // Debounce: act only after the file has been quiet for 300 ms.
            if( signature != state.pendingSig )
            {
                state.pendingSig = signature;
                state.pendingSince = now;
                continue;
            }

            if( now - state.pendingSince < 300 )
                continue;

            std::string content;

            if( !readFile( path, content ) || !completeSexpr( content ) )
            {
                state.pendingSince = now;   // a partial write: wait for it to finish
                continue;
            }

            // A clean frame reloads; not while a dialog or an interactive tool holds its items.
            // Keep the change pending and look again on the next poll.
            if( e->ops.busy && e->ops.busy() && !( e->ops.modified && e->ops.modified() ) )
                continue;

            // Stable over the quiet period and complete.  Only a real content change counts.
            state.signature = signature;
            state.pendingSig.clear();
            std::string hash = contentHash( content );

            if( !state.hash.empty() && hash == state.hash )
                continue;

            state.hash = hash;
            externalChange( frame, path );
            return;   // one change per poll; frames may have changed
        }
    }
}


void BACKPLANE_EMBED::externalChange( wxFrame* aFrame, const wxString& aPath )
{
    const FRAME_ENTRY* e = entry( aFrame );

    if( !e )
        return;

    if( e->ops.modified && e->ops.modified() )
    {
        // Never clobber the person's edits: ask, here and in KiCad's infobar.
        m_conflicts[aFrame] = aPath;

        if( e->ops.showConflict )
            e->ops.showConflict( aPath );

        PushEvent( EMBED_EVENT_TYPE::RELOAD_CONFLICT, info( *e ), aPath.ToStdString( wxConvUTF8 ) );
        return;
    }

    if( doReload( aFrame ) == EMBED_RELOAD_RESULT::RELOADED )
    {
        if( const FRAME_ENTRY* after = entry( aFrame ) )
        {
            PushEvent( EMBED_EVENT_TYPE::DOCUMENT_RELOADED, info( *after ),
                       aPath.ToStdString( wxConvUTF8 ) );
        }
    }
}


EMBED_RELOAD_RESULT BACKPLANE_EMBED::doReload( wxFrame* aFrame )
{
    const FRAME_ENTRY* e = entry( aFrame );

    if( !e || !e->ops.reload )
        return EMBED_RELOAD_RESULT::UNKNOWN;

    EMBED_FRAME_OPS ops = e->ops;

    if( m_conflicts.erase( aFrame ) && ops.showConflict )
        ops.showConflict( wxEmptyString );

    ++m_reloading;
    bool ok = false;
    TRACE_SCOPE trace( "embed:reload" );

    try
    {
        ok = ops.reload();
    }
    catch( ... )
    {
        ok = false;
    }

    --m_reloading;

    // What is on disk now is what the frame has.
    if( entry( aFrame ) && ops.watchedFiles )
    {
        for( const wxString& file : ops.watchedFiles() )
            baseline( normalPath( file ) );
    }

    return ok ? EMBED_RELOAD_RESULT::RELOADED : EMBED_RELOAD_RESULT::UNKNOWN;
}


EMBED_RELOAD_RESULT BACKPLANE_EMBED::Reload( wxFrame* aFrame, bool aDiscard )
{
    const FRAME_ENTRY* e = entry( aFrame );

    if( !e )
        return EMBED_RELOAD_RESULT::UNKNOWN;

    // Only frames that watch files can reload (not yet the library editors).
    if( !e->ops.watchedFiles || e->ops.watchedFiles().empty() )
        return EMBED_RELOAD_RESULT::UNKNOWN;

    bool modified = e->ops.modified && e->ops.modified();

    if( modified && !aDiscard )
        return EMBED_RELOAD_RESULT::CONFLICT;

    if( !modified && e->ops.watchedFiles )
    {
        bool same = true;

        for( const wxString& file : e->ops.watchedFiles() )
        {
            // Untouched since the frame loaded or saved it: same signature (a stat, no read).
            wxString path = normalPath( file );
            auto     it = m_files.find( path );

            if( it == m_files.end() || fileSignature( path ) != it->second.signature )
                same = false;
        }

        if( same )
            return EMBED_RELOAD_RESULT::UNCHANGED;
    }

    EMBED_RELOAD_RESULT result = doReload( aFrame );

    if( result == EMBED_RELOAD_RESULT::RELOADED )
    {
        if( const FRAME_ENTRY* after = entry( aFrame ) )
            PushEvent( EMBED_EVENT_TYPE::DOCUMENT_RELOADED, info( *after ),
                       after->document.ToStdString( wxConvUTF8 ) );
    }

    return result;
}


EMBED_RELOAD_RESULT BACKPLANE_EMBED::ResolveConflict( wxFrame* aFrame, bool aReload )
{
    const FRAME_ENTRY* e = entry( aFrame );

    if( !e )
        return EMBED_RELOAD_RESULT::UNKNOWN;

    if( aReload )
        return Reload( aFrame, true );

    // Keep the person's edits (and their undo stack); the next save overwrites the file.
    if( m_conflicts.erase( aFrame ) && e->ops.showConflict )
        e->ops.showConflict( wxEmptyString );

    return EMBED_RELOAD_RESULT::UNCHANGED;
}


// ---- Frame trace ---------------------------------------------------------------------------

namespace
{
long long nowUs()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
                   std::chrono::system_clock::now().time_since_epoch() )
            .count();
}


std::string jsonEscape( const std::string& aText )
{
    std::string out;

    for( char c : aText )
    {
        if( c == '"' || c == '\\' )
            out += '\\';

        if( static_cast<unsigned char>( c ) >= 0x20 )
            out += c;
    }

    return out;
}
} // namespace


namespace
{
/// The process's start, as near as a static initializer of kicommon gets
const std::chrono::steady_clock::time_point s_processStart = std::chrono::steady_clock::now();
}


void BACKPLANE_EMBED::StartupMark( const std::string& aWhat )
{
    double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now()
                                                           - s_processStart ).count();
    std::string line = fmt::format( "startup +{:.0f} ms: {}", ms, aWhat );

    {
        std::lock_guard<std::mutex> lock( m_markMutex );
        m_lastMark = line;
    }

    if( m_enabled || !m_apiSocket.empty() )
    {
        fprintf( stderr, "kicad embed %s\n", line.c_str() );
        fflush( stderr );
    }

    KIPLATFORM::EMBED::TraceLine( line );

    if( m_traceFile )
    {
        fprintf( m_traceFile, "{\"kind\":\"mark\",\"t\":%.3f,\"what\":\"%s\"}\n", nowUs() / 1000.0,
                 jsonEscape( aWhat ).c_str() );
    }
}


std::string BACKPLANE_EMBED::LastStartupMark() const
{
    std::lock_guard<std::mutex> lock( m_markMutex );
    return m_lastMark;
}


bool BACKPLANE_EMBED::TraceStart( const wxString& aPath, double aThresholdMs )
{
    m_traceFile = fopen( aPath.ToStdString( wxConvUTF8 ).c_str(), "a" );

    if( !m_traceFile )
        return false;

    setvbuf( m_traceFile, nullptr, _IOLBF, 0 );
    m_traceThreshold = aThresholdMs;
    KIPLATFORM::EMBED::InstallLoopTimer( [this]( double aStart, double aDur ) { traceLoop( aStart, aDur ); } );
    fprintf( m_traceFile, "{\"kind\":\"start\",\"t\":%.3f,\"threshold_ms\":%.1f}\n", nowUs() / 1000.0,
             aThresholdMs );
    return true;
}


void BACKPLANE_EMBED::TraceNote( const std::string& aWhat )
{
    if( !m_traceFile )
        return;

    std::lock_guard<std::mutex> lock( m_traceMutex );

    for( std::pair<std::string, int>& note : m_traceNotes )
    {
        if( note.first == aWhat )
        {
            note.second++;
            return;
        }
    }

    if( m_traceNotes.size() < 64 )
        m_traceNotes.emplace_back( aWhat, 1 );
}


void BACKPLANE_EMBED::TraceSpan( const std::string& aWhat, double aMs )
{
    if( !m_traceFile )
        return;

    TraceNote( aWhat );
    fprintf( m_traceFile, "{\"kind\":\"span\",\"t\":%.3f,\"ms\":%.3f,\"what\":\"%s\"}\n",
             nowUs() / 1000.0 - aMs, aMs, jsonEscape( aWhat ).c_str() );
}


void BACKPLANE_EMBED::traceLoop( double aStartMs, double aDurMs )
{
    std::vector<std::pair<std::string, int>> notes;

    {
        std::lock_guard<std::mutex> lock( m_traceMutex );
        notes.swap( m_traceNotes );
    }

    if( !m_traceFile || aDurMs < m_traceThreshold )
        return;

    std::string ran;

    for( const auto& [note, count] : notes )
    {
        ran += ( ran.empty() ? "\"" : ",\"" ) + jsonEscape( note );
        ran += ( count > 1 ? "*" + std::to_string( count ) : std::string() ) + "\"";
    }

    fprintf( m_traceFile, "{\"kind\":\"loop\",\"t\":%.3f,\"ms\":%.3f,\"ran\":[%s]}\n", aStartMs,
             aDurMs, ran.c_str() );
}


BACKPLANE_EMBED::TRACE_SCOPE::TRACE_SCOPE( std::string aWhat, double aMinMs ) :
        m_what( std::move( aWhat ) ),
        m_minMs( aMinMs ),
        m_startUs( 0 ),
        m_on( BACKPLANE_EMBED::Get().Tracing() )
{
    if( m_on )
        m_startUs = nowUs();
}


BACKPLANE_EMBED::TRACE_SCOPE::~TRACE_SCOPE()
{
    if( !m_on )
        return;

    double ms = ( nowUs() - m_startUs ) / 1000.0;

    if( ms >= m_minMs )
        BACKPLANE_EMBED::Get().TraceSpan( m_what, ms );
    else
        BACKPLANE_EMBED::Get().TraceNote( m_what );
}


// ---- Prewarm --------------------------------------------------------------------------------

void BACKPLANE_EMBED::SetPrewarmOpening( EMBED_FRAME_KIND aKind, bool aOpening )
{
    if( aOpening )
        m_prewarmOpening.insert( aKind );
    else
        m_prewarmOpening.erase( aKind );
}


bool BACKPLANE_EMBED::PrewarmOpening( FRAME_T aType ) const
{
    return m_enabled && m_prewarmOpening.count( KindOf( aType ) ) > 0;
}


void BACKPLANE_EMBED::SetHostGeometryLater( int aX, int aY, int aWidth, int aHeight, bool aVisible,
                                            bool aRaise )
{
    // Its slot now, on the events socket's thread: the moment of receipt fixes its order
    EMBED_HOST_ORDER::OP op;
    op.kind = EMBED_HOST_ORDER::KIND::GEOMETRY;
    op.geometry = { aX, aY, aWidth, aHeight, aVisible, aRaise };
    m_hostQueue.Submit( op );

    if( !wxTheApp )
        return;

    // macOS: also a drain for a native modal AppKit runs ("Recover Unsaved Changes" at a
    // project's open, a message, file or folder dialog later), so the container's rect still
    // reaches KiCad and centreOnHost places the modal on the pane.  CallAfter waits there:
    // wxMessageDialog, wxFileDialog and wxDirDialog::ShowModal hold a wxCFEventLoopPauseIdleEvents,
    // and wx's common-mode observer skips ProcessPendingEvents while paused (wx 3.2.8, 3.3.4);
    // before OnRun there is no wx loop at all.  It runs only in a modal session, one waits at a
    // time, and DrainHost applies geometry and visibility only (SetHostRect); outside a modal
    // CallAfter below drains as before.
    if( !m_hostModalDrainPosted.exchange( true )
        && !KIPLATFORM::EMBED::PostToMainModal(
                [this]()
                {
                    m_hostModalDrainPosted = false;
                    DrainHost();
                } ) )
    {
        m_hostModalDrainPosted = false;
    }

    // One pending drain at a time; a running task's pumps drain too (ServeDuringTask), since they
    // do not run wx's queues
    if( m_hostDrainPosted.exchange( true ) )
        return;

    wxTheApp->CallAfter(
            [this]()
            {
                m_hostDrainPosted = false;
                DrainHost();
            } );
}


uint64_t BACKPLANE_EMBED::ReserveHostSlot( const std::string& aType )
{
    static const std::string package = "kiapi.backplane.embed.";

    if( aType.compare( 0, package.size(), package ) != 0 )
        return 0;

    std::string name = aType.substr( package.size() );

    if( name != "SetHostGeometry" && name != "ShowFrame" && name != "HideFrame" && name != "OpenGerbers" )
        return 0;

    return m_hostQueue.Reserve();
}


BACKPLANE_EMBED::HOST_REQUEST::HOST_REQUEST( uint64_t aSlot )
{
    BACKPLANE_EMBED& embed = BACKPLANE_EMBED::Get();
    m_previous = embed.m_hostSlot;
    m_previousBegun = embed.m_hostSlotBegun;
    m_previousDeferred = embed.m_hostSlotDeferred;
    m_previousKind = embed.m_hostSlotKind;
    embed.m_hostSlot = aSlot;
    embed.m_hostSlotBegun = false;
    embed.m_hostSlotDeferred = false;
}


BACKPLANE_EMBED::HOST_REQUEST::~HOST_REQUEST()
{
    BACKPLANE_EMBED& embed = BACKPLANE_EMBED::Get();

    if( uint64_t slot = embed.m_hostSlot )
    {
        if( embed.m_hostSlotBegun )
        {
            // Applied at HostBarrier: the slot now only lets later ones through.  Deferred (an
            // earlier request was still open then): the slot carries the effect, applied in turn.
            EMBED_HOST_ORDER::OP done;
            done.kind = embed.m_hostSlotDeferred ? embed.m_hostSlotKind : EMBED_HOST_ORDER::KIND::BARRIER;
            embed.m_hostQueue.Fill( slot, done );
        }
        else
        {
            embed.m_hostQueue.Cancel( slot );   // refused, failed, or a geometry already filled
        }
    }

    embed.m_hostHeld.erase( embed.m_hostSlot );
    embed.m_hostSlot = m_previous;
    embed.m_hostSlotBegun = m_previousBegun;
    embed.m_hostSlotDeferred = m_previousDeferred;
    embed.m_hostSlotKind = m_previousKind;
    embed.DrainHost();
}


void BACKPLANE_EMBED::HostGeometryNow( int aX, int aY, int aWidth, int aHeight, bool aVisible,
                                       bool aRaise )
{
    EMBED_HOST_ORDER::OP op;
    op.kind = EMBED_HOST_ORDER::KIND::GEOMETRY;
    op.geometry = { aX, aY, aWidth, aHeight, aVisible, aRaise };

    if( m_hostSlot )
    {
        m_hostQueue.Fill( m_hostSlot, op );
        m_hostSlot = 0;   // filled: the scope's end has nothing left to drop
    }
    else
    {
        m_hostQueue.Submit( op );
    }

    DrainHost();
}


void BACKPLANE_EMBED::HostBarrier( bool aExplicitShow )
{
    if( !m_hostSlot || m_hostSlotBegun )
        return;

    // Everything received before this request, then its own effect; its slot stays open, so
    // nothing received after it is applied until the request returns
    m_hostSlotBegun = true;
    m_hostSlotKind = aExplicitShow ? EMBED_HOST_ORDER::KIND::SHOW : EMBED_HOST_ORDER::KIND::BARRIER;

    std::vector<EMBED_HOST_ORDER::OP> earlier = m_hostQueue.TakeReady( m_hostSlot );

    for( const EMBED_HOST_ORDER::OP& op : earlier )
        applyHostOp( op );

    // An earlier request still unhandled (one dispatch never leaves this so, but nothing here
    // relies on that): this one's effect waits for its turn.  Its slot is filled with it when the
    // request returns and applied in order then.
    if( m_hostQueue.HasReadyOrOpen( m_hostSlot ) )
    {
        m_hostSlotDeferred = true;
        return;
    }

    EMBED_HOST_ORDER::OP self;
    self.kind = m_hostSlotKind;
    self.seq = m_hostSlot;
    applyHostOp( self );
    m_hostHeld[m_hostSlot] = std::chrono::steady_clock::now();
}


void BACKPLANE_EMBED::DrainHost()
{
    if( m_hostDraining || !wxThread::IsMain() )
        return;

    m_hostDraining = true;

    // A show or hide that has applied its effect but whose request is still running (a dialog,
    // a long load) holds later requests back for at most HOST_HOLD_MS: their effects come after
    // its own either way
    auto now = std::chrono::steady_clock::now();

    for( auto it = m_hostHeld.begin(); it != m_hostHeld.end(); )
    {
        if( now - it->second >= std::chrono::milliseconds( HOST_HOLD_MS ) )
        {
            // Only slots whose own effect was applied are ever here (HostBarrier, not deferred):
            // an empty or deferred slot keeps holding the queue however long it is open
            if( m_traceFile )
            {
                TraceNote( fmt::format( "host:release #{} after {} ms (its effect applied, its request still running)",
                                        it->first,
                                        std::chrono::duration_cast<std::chrono::milliseconds>( now - it->second ).count() ) );
            }

            m_hostQueue.MarkPassable( it->first );
            it = m_hostHeld.erase( it );
        }
        else
        {
            ++it;
        }
    }

    for( std::vector<EMBED_HOST_ORDER::OP> ready = m_hostQueue.TakeReady(); !ready.empty();
         ready = m_hostQueue.TakeReady() )
    {
        for( const EMBED_HOST_ORDER::OP& op : ready )
            applyHostOp( op );
    }

    m_hostDraining = false;
}


void BACKPLANE_EMBED::applyHostOp( const EMBED_HOST_ORDER::OP& aOp )
{
    EMBED_HOST_ORDER::STATE before = m_hostState;
    m_hostState = EMBED_HOST_ORDER::Reduce( m_hostState, aOp );

    bool apply = aOp.kind == EMBED_HOST_ORDER::KIND::GEOMETRY
                 || m_hostState.geometry.visible != before.geometry.visible;

    if( !apply )
        return;

    const EMBED_HOST_ORDER::GEOMETRY& g = m_hostState.geometry;
    bool raise = aOp.kind == EMBED_HOST_ORDER::KIND::GEOMETRY && aOp.geometry.raise;

    if( m_traceFile )
    {
        TraceNote( fmt::format( "host:{} #{} {},{} {}x{}{}{}",
                                aOp.kind == EMBED_HOST_ORDER::KIND::GEOMETRY ? "geometry" : "show",
                                aOp.seq, g.x, g.y, g.width, g.height, g.visible ? "" : " hidden",
                                raise ? " raise" : "" ) );
    }

    KIPLATFORM::EMBED::SetHostRect( g.x, g.y, g.width, g.height, g.visible, raise );
}


void BACKPLANE_EMBED::Prewarm( wxFrame* aFrame, int aWidth, int aHeight )
{
    if( !IsEmbedded( aFrame ) || aFrame->IsShown() || m_prewarming.count( aFrame ) )
        return;

    // Lay it out and paint it once off-screen (clipped by the container, so nothing shows),
    // which builds its layout, its canvas's GL context and its first view; then hide it again.
    m_prewarming.insert( aFrame );
    TRACE_SCOPE trace( "embed:prewarm@" + aFrame->GetName().ToStdString( wxConvUTF8 ) );
    // Parked before the show: on macOS ParkForPrewarm makes the window transparent and ignoring
    // the mouse, and the show then orders it in behind everything; shown first, it would flash
    KIPLATFORM::EMBED::ParkForPrewarm( aFrame, std::max( aWidth, 400 ), std::max( aHeight, 300 ) );

    // Never activated: on Windows an activated prewarm kept the activation while hidden, and the
    // next click on an editor tab gave the person's keys to it.  A focus it takes anyway (a
    // SetFocus while it is built or first painted) goes back where it was before it is hidden.
    uint64_t focusBefore = KIPLATFORM::EMBED::FocusedWindow();
    WithShowAllowed( [&]() { KIPLATFORM::EMBED::ShowInactive( aFrame ); } );
    KIPLATFORM::EMBED::ReturnFocusFrom( aFrame, focusBefore );

    wxWeakRef<wxFrame> weak( aFrame );

    // Hidden again after it has had time to paint (the paint comes from the next frames)
    aFrame->CallAfter(
            [this, weak, aWidth, aHeight, focusBefore]()
            {
                wxFrame* frame = weak.get();

                if( !frame )
                    return;

                wxTimer* later = new wxTimer();
                later->Bind( wxEVT_TIMER,
                             [this, weak, later, aWidth, aHeight, focusBefore]( wxTimerEvent& )
                             {
                                 later->Stop();

                                 if( wxFrame* f = weak.get(); f && m_prewarming.count( f ) )
                                 {
                                     // Unmapped natively rather than hidden: it stays shown
                                     // to the toolkit, so the host may map it directly
                                     // (FrameInfo.realized), with no first-map cost
                                     KIPLATFORM::EMBED::ReturnFocusFrom( f, focusBefore );
                                     KIPLATFORM::EMBED::UnmapNative( f );
                                     KIPLATFORM::EMBED::SetFrameGeometry( f, 0, 0, std::max( aWidth, 400 ),
                                                                          std::max( aHeight, 300 ) );
                                     m_prewarming.erase( f );
                                 }

                                 wxTheApp->CallAfter( [later]() { delete later; } );
                             } );
                later->StartOnce( 400 );
            } );
}


void BACKPLANE_EMBED::EndPrewarm( wxFrame* aFrame )
{
    if( m_prewarming.erase( aFrame ) )
    {
        // Shown for real before the off-screen paint finished: back to the holder's origin
        wxSize size = aFrame->GetSize();
        KIPLATFORM::EMBED::SetFrameGeometry( aFrame, 0, 0, size.x, size.y );
    }
}


void BACKPLANE_EMBED::CanvasDrawn( wxWindow* aCanvas )
{
    if( m_awaitingDrawn <= 0 || !aCanvas )
        return;

    wxFrame*     frame = dynamic_cast<wxFrame*>( wxGetTopLevelParent( aCanvas ) );
    FRAME_ENTRY* e = frame ? entry( frame ) : nullptr;

    if( !e || !e->awaitDrawn || m_prewarming.count( frame ) || !KIPLATFORM::EMBED::IsMapped( frame ) )
        return;

    e->awaitDrawn = false;
    m_awaitingDrawn--;

    double ms = std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - e->shownAt )
                        .count();
    wxSize size = aCanvas->GetClientSize();
    TraceNote( "embed:drawn@" + frame->GetName().ToStdString( wxConvUTF8 ) );
    PushEvent( EMBED_EVENT_TYPE::FRAME_DRAWN, info( *e ),
               fmt::format( "{{\"ms\":{:.1f},\"canvas\":[{},{}]}}", ms, size.x, size.y ) );
}


void BACKPLANE_EMBED::Notice( wxWindow* aWindow, const std::string& aKind, const wxString& aTitle,
                              const wxString& aDetail, bool aError )
{
    std::string title = aTitle.ToStdString( wxConvUTF8 );
    std::string detail = aDetail.ToStdString( wxConvUTF8 );

    fprintf( stderr, "kicad embed: notice %s: %s%s%s\n", aKind.c_str(), title.c_str(),
             detail.empty() ? "" : ": ", detail.c_str() );
    TraceNote( "notice:" + aKind + ":" + title );

    // Every frame that hits the same failure would say it again: the host hears it once
    if( !m_noticesSent.insert( aKind + "\n" + title ).second )
        return;

    wxFrame* frame = aWindow ? wxDynamicCast( wxGetTopLevelParent( aWindow ), wxFrame ) : nullptr;

    nlohmann::json j = { { "kind", aKind }, { "title", title }, { "detail", detail }, { "error", aError } };

    PushEvent( EMBED_EVENT_TYPE::NOTICE, frame ? Info( frame ) : EMBED_FRAME_INFO(), j.dump() );
}


bool BACKPLANE_EMBED::Prewarming() const
{
    return !m_prewarming.empty() || m_quietShowRequests > 0;
}
