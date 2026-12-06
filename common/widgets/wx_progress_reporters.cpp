/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2017 CERN
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * Author: Tomasz Wlostowski <tomasz.wlostowski@cern.ch>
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

#include <thread>
#include <wx/app.h>
#include <wx/evtloop.h>
#include <wx/frame.h>
#include <wx/utils.h>
#include <backplane_embed.h>
#include <kiplatform/embed.h>
#include <widgets/ui_common.h>
#include <widgets/wx_event_utils.h>
#include <widgets/wx_progress_reporters.h>
#include <wx/dcclient.h>


/// What wxGenericProgressDialog::Update() does after each update and the hidden dialog no longer
/// does: let pending UI events (sizes, layout, paints) run, but no user input.  A load relies on
/// it: a frame being laid out during it gets its real size before the load's zoom-to-fit.
static void yieldLikeTheDialog()
{
    if( wxEventLoopBase* loop = wxEventLoopBase::GetActive() )
        loop->YieldFor( wxEVT_CATEGORY_UI );
}


static wxString getPlaceholderText()
{
    const int c_numChars = 80;

    return wxString( L'\u2002', c_numChars ); // EN SPACE
}


WX_PROGRESS_REPORTER::WX_PROGRESS_REPORTER( wxWindow* aParent, const wxString& aTitle, int aNumPhases, int aCanAbort,
                                            bool aReserveSpaceForMessage ) :
        PROGRESS_REPORTER_BASE( aNumPhases ),
        WX_PROGRESS_REPORTER_BASE(),
        m_appProgressIndicator( aParent ),
        m_reservedSize( aReserveSpaceForMessage ),
        m_updateThrottle( std::chrono::milliseconds( 100 ) ),
        m_lastUpdateResult( true ),
        m_indeterminate( false ),
        m_shownPhase( -1 )
{
    // Embedded, the job is the host's to draw: the dialog is created (Create() shows it, which
    // Show() vetoes) and never maps.  Before Create(), so that veto already holds.
    if( BACKPLANE_EMBED::Get().Enabled() && !wxGetEnv( wxS( "BACKPLANE_KICAD_PROGRESS_DIALOGS" ), nullptr ) )
    {
        m_embedJob = BACKPLANE_EMBED::Get().ProgressBegin( aParent, aTitle, aCanAbort != 0 );
        m_focusBefore = wxWindow::FindFocus();
    }

    // Embedded, no parent for the never-shown dialog: wxGenericProgressDialog disables its
    // parent's top-level for the job, and disabling the embedded frame dropped the keyboard and,
    // on Windows, made Windows activate other KiCad top-levels and then hand the foreground to the
    // desktop instead of the host (Carbon, 0f96e1162f).  With no parent nothing is disabled.
    WX_PROGRESS_REPORTER_BASE::Create( aTitle,
                                       aReserveSpaceForMessage ? getPlaceholderText() : wxString( wxEmptyString ),
                                       1, m_embedJob ? nullptr : aParent,
                                       // wxPD_APP_MODAL |   // Don't use; messes up OSX when called from
                                       // quasi-modal dialog
                                       wxPD_AUTO_HIDE | // *MUST* use; otherwise wxWidgets will spin
                                                        // up another event loop on completion which
                                                        // causes all sorts of grief
                                               aCanAbort | wxPD_ELAPSED_TIME );

    // wxAppProgressIndicator doesn't like value > max, ever. However there are some risks
    // with multithreaded setting of those values making a mess
    // the cop out is just to set the progress to "indeterminate"
    m_appProgressIndicator.Pulse();
}


WX_PROGRESS_REPORTER::~WX_PROGRESS_REPORTER()
{
    if( m_embedJob )
    {
        BACKPLANE_EMBED::Get().ProgressEnd( m_embedJob );

        // The keyboard after a host's check run (RunChecks), only while KiCad's frame still has it
        // (never from the host) and the person has not put it somewhere else meanwhile.  The
        // frame is no longer disabled for the job (no parent above), so the keyboard usually
        // stays where it was; where it goes:
        //  - to the text field the person was typing in (the caret stays, the next key lands there);
        //  - to the canvas, when it had it;
        //  - otherwise to the canvas too: a control nobody chose (the side panel wx focuses by
        //    default on a fresh frame) would take the first Ctrl+A and Ctrl+C for its own list.
        ReenableOtherWindows();

        if( wxWindow* before = m_focusBefore.get() )
        {
            wxWeakRef<wxWindow> recorded( before );
            wxWeakRef<wxWindow> top( wxGetTopLevelParent( before ) );
            wxWindow*           dialog = this;

            auto giveBack =
                    [recorded, top, dialog]()
                    {
                        wxWindow* was = recorded.get();
                        wxFrame*  frame = wxDynamicCast( top.get(), wxFrame );

                        if( !was || !frame )
                            return;

                        BACKPLANE_EMBED& embed = BACKPLANE_EMBED::Get();

                        if( !embed.FrameHasKeyboard( frame ) )
                            return;

                        wxWindow* now = wxWindow::FindFocus();

                        auto name = []( wxWindow* aWin ) -> std::string
                                    {
                                        return aWin ? wxString( aWin->GetClassInfo()->GetClassName() )
                                                              .ToStdString()
                                                    : std::string( "nothing" );
                                    };

                        KIPLATFORM::EMBED::TraceLine( "check give-back: was " + name( was ) + ", now "
                                                      + name( now ) );

                        // Moved by the person meanwhile (anywhere but where it was): left there
                        if( now && now != was && now != frame && now != dialog
                            && wxGetTopLevelParent( now ) != dialog )
                        {
                            return;
                        }

                        wxWindow* canvas = embed.Canvas( frame );
                        bool      onCanvas = canvas && ( was == canvas || canvas->IsDescendant( was ) );
                        wxWindow* target = ( onCanvas || KIUI::IsInputControlFocused( was ) ) ? was : canvas;

                        if( !target || target == now || !target->IsShownOnScreen() || !target->IsEnabled() )
                            return;

                        target->SetFocus();
                    };

            giveBack();

            // focus events arrive later (GTK): look again once they have
            if( wxTheApp )
                wxTheApp->CallAfter( [giveBack]() { giveBack(); } );
        }
    }
}


void WX_PROGRESS_REPORTER::SetTitle( const wxString& aTitle )
{
    WX_PROGRESS_REPORTER_BASE::SetTitle( aTitle );

    if( m_embedJob )
        BACKPLANE_EMBED::Get().ProgressUpdate( m_embedJob, -1.0, wxEmptyString, aTitle );
}


bool WX_PROGRESS_REPORTER::Show( bool aShow )
{
    if( aShow && m_embedJob )
        return false;

    return WX_PROGRESS_REPORTER_BASE::Show( aShow );
}


void WX_PROGRESS_REPORTER::PinMessage( const wxString& aMessage )
{
    std::lock_guard<std::mutex> guard( m_mutex );

    m_messageChanged = m_rptMessage != aMessage;
    m_rptMessage = aMessage;
    m_messagePinned = true;
}


void WX_PROGRESS_REPORTER::UnpinMessage()
{
    std::lock_guard<std::mutex> guard( m_mutex );

    m_messagePinned = false;
}


void WX_PROGRESS_REPORTER::Report( const wxString& aMessage )
{
    // Checked and written under one lock, so a worker's report cannot land after a pin
    std::lock_guard<std::mutex> guard( m_mutex );

    if( m_messagePinned )
        return;

    m_messageChanged = m_rptMessage != aMessage;
    m_rptMessage = aMessage;
}


bool WX_PROGRESS_REPORTER::updateUI()
{
    const int phase = m_phase.load();

    if( !shouldRefresh( m_progress.load(), m_maxProgress.load(), phase, m_numPhases.load(), m_shownPhase.load(),
                        m_refreshOnPhaseChange, m_updateThrottle ) )
    {
        return !m_cancelled.load() && m_lastUpdateResult.load();
    }

    m_shownPhase.store( phase );

    int cur = CurrentProgress();

    if( cur < 0 || cur > 1000 )
        cur = 0;

    SetRange( 1000 );

    wxString message; // Empty message means unchanged
    {
        std::lock_guard<std::mutex> guard( m_mutex );
        bool                        messageChanged = m_messageChanged.exchange( false );

        if( messageChanged )
            message = m_rptMessage;
    }

    // Remove trailing newline
    if( !message.empty() && message.Last() == '\n' )
        message.RemoveLast();

    if( m_embedJob )
    {
        // The host draws it; nothing here is shown.  The UI keeps handling events as before.
        BACKPLANE_EMBED& embed = BACKPLANE_EMBED::Get();
        embed.ProgressUpdate( m_embedJob, m_indeterminate.load() ? -1.0 : cur / 1000.0, message );
        yieldLikeTheDialog();
        DrainPendingEvents();

        bool keepGoing = !embed.ProgressCancelled( m_embedJob );

        if( !keepGoing )
            m_cancelled.store( true );

        m_lastUpdateResult.store( keepGoing );
        return keepGoing;
    }

    if( m_reservedSize && !message.empty() )
    {
        wxSize maxSize = GetTextExtent( getPlaceholderText() );

        wxClientDC dc( this );
        message = wxControl::Ellipsize( message, dc, wxELLIPSIZE_MIDDLE, maxSize.x );
    }

    // Allowing interaction with other windows has unintended consequences
    wxWindowDisabler ed( this );

    // Past the declared phases the gauge maximum would finish the dialog early and hide its Cancel button
    bool pulse = m_indeterminate.load() || phase >= m_numPhases.load();

    // Returns false when cancelled (if it's a cancellable dialog). A phase whose total is not
    // known yet pulses instead, so the gauge shows that work is still going on.
    bool diag = pulse ? WX_PROGRESS_REPORTER_BASE::Pulse( message )
                      : WX_PROGRESS_REPORTER_BASE::Update( cur, message );

    if( !message.empty() )
        Fit();

    DrainPendingEvents( drainCategories() );

    m_lastUpdateResult.store( diag );

    // Time the interval from the end of the refresh so a slow display cannot starve the work
    m_updateThrottle.Restart();

    return diag;
}


GAUGE_PROGRESS_REPORTER::GAUGE_PROGRESS_REPORTER( wxWindow* aParent, int aNumPhases ) :
        PROGRESS_REPORTER_BASE( aNumPhases ),
        wxGauge( aParent, wxID_ANY, 1000, wxDefaultPosition, wxDefaultSize, wxGA_HORIZONTAL,
                 wxDefaultValidator, wxGaugeNameStr )
{
}


bool GAUGE_PROGRESS_REPORTER::updateUI()
{
    int cur = CurrentProgress();

    if( cur < 0 || cur > 1000 )
        cur = 0;

    wxGauge::SetValue( cur );

    DrainPendingEvents( wxEVT_CATEGORY_UI );

    return true;  // No cancel button on a wxGauge
}
