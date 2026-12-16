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

#include "mb_sch_frame.h"
#include "dialog_mb_connection_manager.h"
#include <dialog_shim.h>

#include <multiboard/mb_discovery.h>
#include <multiboard/mb_eco.h>

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/dcbuffer.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/settings.h>
#include <tool/actions.h>
#include <tool/tool_action.h>
#include <tool/tool_event.h>
#include "../kicad_manager_frame.h"
#include <wx/stattext.h>
#include <wx/textctrl.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <sstream>

namespace MULTIBOARD
{

class MB_SCH_CANVAS : public wxPanel
{
public:
    MB_SCH_CANVAS( wxWindow* aParent, MB_SCH_FRAME* aOwner ) :
            wxPanel( aParent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE ),
            m_owner( aOwner )
    {
        SetBackgroundStyle( wxBG_STYLE_PAINT );
        Bind( wxEVT_PAINT, &MB_SCH_CANVAS::OnPaint, this );
        Bind( wxEVT_LEFT_DOWN, &MB_SCH_CANVAS::OnLeftDown, this );
        Bind( wxEVT_LEFT_UP, &MB_SCH_CANVAS::OnLeftUp, this );
        Bind( wxEVT_MOTION, &MB_SCH_CANVAS::OnMotion, this );
        Bind( wxEVT_MOUSEWHEEL, &MB_SCH_CANVAS::OnWheel, this );
        Bind( wxEVT_SIZE, [this]( wxSizeEvent& aEvent )
              {
                  if( m_fitted )
                      FitView();

                  aEvent.Skip();
              } );
    }

    void FitView()
    {
        m_fitted = true;
        const auto& sch = m_owner->Schematic();
        if( sch.modules.empty() )
        {
            m_zoom = 3.8;
            m_panX = 20.0;
            m_panY = 20.0;
            Refresh();
            return;
        }

        double minX = 1e9, minY = 1e9, maxX = -1e9, maxY = -1e9;
        for( const auto& m : sch.modules )
        {
            minX = std::min( minX, m.sch_x_mm );
            minY = std::min( minY, m.sch_y_mm );
            maxX = std::max( maxX, m.sch_x_mm + m.sch_w_mm );
            maxY = std::max( maxY, m.sch_y_mm + std::max( m.sch_h_mm, 24.0 + m.entries.size() * 15.0 ) );
        }

        // Leave room on the right for same-column routed connections and their labels
        for( const auto& c : sch.connections )
        {
            const auto* fMod = sch.FindModule( c.from_module );
            const auto* tMod = sch.FindModule( c.to_module );
            if( fMod && tMod && std::abs( fMod->sch_x_mm - tMod->sch_x_mm ) < 20.0 )
                maxX = std::max( maxX, std::max( fMod->sch_x_mm + fMod->sch_w_mm,
                                                 tMod->sch_x_mm + tMod->sch_w_mm ) + 48.0 );
        }

        const wxSize sz = GetClientSize();
        const double cw = std::max( 200.0, static_cast<double>( sz.x ) - 110.0 );
        const double ch = std::max( 200.0, static_cast<double>( sz.y ) - 120.0 );
        const double bw = std::max( 40.0, maxX - minX );
        const double bh = std::max( 40.0, maxY - minY );
        m_zoom = std::clamp( std::min( cw / bw, ch / bh ), 0.1, 5.5 );
        m_panX = ( sz.x - bw * m_zoom ) * 0.5 - minX * m_zoom;
        m_panY = ( sz.y - bh * m_zoom ) * 0.5 - minY * m_zoom;
        Refresh();
    }

private:
    wxPoint2DDouble ToScreen( double aMmX, double aMmY ) const
    {
        return { m_panX + aMmX * m_zoom, m_panY + aMmY * m_zoom };
    }

    wxPoint2DDouble ToWorld( const wxPoint& aPt ) const
    {
        return { ( aPt.x - m_panX ) / m_zoom, ( aPt.y - m_panY ) / m_zoom };
    }

    double ModuleHeightMm( const MB_MODULE& aMod ) const
    {
        return std::max( aMod.sch_h_mm, 24.0 + static_cast<double>( aMod.entries.size() ) * 15.0 );
    }

    wxPoint2DDouble EntryPortMm( const MB_MODULE& aMod, size_t aEntryIdx, bool aRightSide ) const
    {
        const double x = aRightSide ? ( aMod.sch_x_mm + aMod.sch_w_mm ) : aMod.sch_x_mm;
        const double y = aMod.sch_y_mm + 22.0 + static_cast<double>( aEntryIdx ) * 15.0;
        return { x, y };
    }

    void OnPaint( wxPaintEvent& )
    {
        wxAutoBufferedPaintDC              dc( this );
        std::unique_ptr<wxGraphicsContext> gc( wxGraphicsContext::Create( dc ) );
        if( !gc )
            return;

        const wxSize sz = GetClientSize();

        const wxColour paper = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOW );
        const wxColour ink = wxSystemSettings::GetColour( wxSYS_COLOUR_WINDOWTEXT );
        const wxColour accent = wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHT );
        const wxColour selectedText = wxSystemSettings::GetColour( wxSYS_COLOUR_HIGHLIGHTTEXT );
        const bool dark = paper.GetLuminance() < ink.GetLuminance();
        const wxColour grid = paper.ChangeLightness( dark ? 108 : 94 );
        const wxColour edge = paper.ChangeLightness( dark ? 136 : 65 );
        const wxColour header = paper.ChangeLightness( dark ? 114 : 88 );
        const wxColour danger = dark ? wxColour( 255, 130, 120 ) : wxColour( 165, 30, 30 );

        // Background
        gc->SetBrush( wxBrush( paper ) );
        gc->SetPen( *wxTRANSPARENT_PEN );
        gc->DrawRectangle( 0, 0, sz.x, sz.y );

        // Engineering grid (10mm)
        const double stepPx = 10.0 * m_zoom;
        if( stepPx >= 12.0 )
        {
            gc->SetPen( wxPen( grid, 1 ) );
            double startX = std::fmod( m_panX, stepPx );
            double startY = std::fmod( m_panY, stepPx );
            for( double x = startX; x < sz.x; x += stepPx )
                gc->StrokeLine( x, 0, x, sz.y );
            for( double y = startY; y < sz.y; y += stepPx )
                gc->StrokeLine( 0, y, sz.x, y );
        }

        const auto& sch = m_owner->Schematic();

        // Count ERC issues per connection and stale status per module
        std::map<std::string, int>  connErrCount;
        std::map<std::string, bool> modStale;
        for( const auto& v : m_owner->Violations() )
        {
            if( !v.connection_id.empty() && v.severity != ERC_SEVERITY::INFO )
                connErrCount[v.connection_id]++;
            if( v.code == ERC_CODE::STALE_CHILD_BOARD && !v.from_module.empty() )
                modStale[v.from_module] = true;
        }

        // Precompute which entry sides have active connections so we only draw connected ports
        std::map<std::string, std::pair<bool, bool>> entryPortUsed; // key -> (leftUsed, rightUsed)
        for( const auto& conn : sch.connections )
        {
            const auto* fMod = sch.FindModule( conn.from_module );
            const auto* tMod = sch.FindModule( conn.to_module );
            if( !fMod || !tMod )
                continue;
            const bool sameCol = std::abs( fMod->sch_x_mm - tMod->sch_x_mm ) < 20.0;
            const bool fromRight = sameCol ? true : ( fMod->sch_x_mm <= tMod->sch_x_mm );
            const bool toRight = sameCol ? true : !fromRight;
            auto&      fFlags = entryPortUsed[conn.from_module + ":" + conn.from_entry];
            if( fromRight )
                fFlags.second = true;
            else
                fFlags.first = true;
            auto& tFlags = entryPortUsed[conn.to_module + ":" + conn.to_entry];
            if( toRight )
                tFlags.second = true;
            else
                tFlags.first = true;
        }

        // Draw child board modules
        wxFont titleFont( 10, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont subFont( 8, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL );
        wxFont entryFont( 9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont badgeFont( 8, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );

        auto drawText = [&]( const wxString& text, double x, double y, double width, double height )
        {
            double w, h;
            gc->GetTextExtent( text, &w, &h );

            if( height < h || width < 12 )
                return;

            wxString fitted = text;

            while( w > width && !fitted.empty() )
            {
                fitted.RemoveLast();
                gc->GetTextExtent( fitted + "…", &w, &h );
            }

            gc->DrawText( fitted == text ? text : fitted + "…", x, y );
        };

        for( const auto& mod : sch.modules )
        {
            const double          hMm = ModuleHeightMm( mod );
            const wxPoint2DDouble tl = ToScreen( mod.sch_x_mm, mod.sch_y_mm );
            const double          wPx = mod.sch_w_mm * m_zoom;
            const double          hPx = hMm * m_zoom;
            const double          hdrH = 12.5 * m_zoom;
            const bool            selected = ( mod.id == m_owner->m_selectedModuleId );

            gc->SetBrush( wxBrush( paper ) );
            gc->SetPen( wxPen( selected ? accent : edge, selected ? 2 : 1 ) );
            gc->DrawRectangle( tl.m_x, tl.m_y, wPx, hPx );
            gc->SetBrush( wxBrush( selected ? accent : header ) );
            gc->SetPen( *wxTRANSPARENT_PEN );
            gc->DrawRectangle( tl.m_x, tl.m_y, wPx, hdrH );

            gc->SetFont( titleFont, selected ? selectedText : ink );
            const wxString modTitle =
                    ( modStale[mod.id] ? _( "[Stale] " ) : wxString() )
                    + wxString::FromUTF8( mod.title.empty() ? mod.id : mod.title );
            drawText( modTitle, tl.m_x + 10, tl.m_y + 3, wPx - 20, hdrH - 3 );

            gc->SetFont( subFont, selected ? selectedText : ink );
            const wxString dims = wxString::Format(
                    "%s  |  %.0fx%.0fmm",
                    wxString::FromUTF8( std::filesystem::path( mod.pcb_path ).filename().string() ),
                    mod.board_w_mm, mod.board_h_mm );
            drawText( dims, tl.m_x + 10, tl.m_y + 21, wPx - 20, hdrH - 21 );

            // Board Entries
            for( size_t ei = 0; ei < mod.entries.size(); ++ei )
            {
                const auto& entry = mod.entries[ei];
                const double ey = tl.m_y + ( 22.0 + static_cast<double>( ei ) * 15.0 ) * m_zoom;
                const double rowH = 11.5 * m_zoom;
                const double rowY = ey - rowH * 0.5;

                // Connector entry
                gc->SetBrush( wxBrush( grid ) );
                gc->SetPen( wxPen( edge, 1 ) );
                gc->DrawRectangle( tl.m_x + 8, rowY, wPx - 16, rowH );

                // Connector ref & pin count
                gc->SetFont( entryFont, ink );
                drawText( wxString::Format( "%s (%zuP)", wxString::FromUTF8( entry.reference ),
                                                entry.pins.size() ),
                              tl.m_x + 14, rowY + 2, wPx - 28, rowH - 2 );

                // Short footprint / value + side
                std::string fpShort = entry.value.empty() ? entry.footprint : entry.value;
                gc->SetFont( subFont, ink );
                drawText( wxString::FromUTF8( fpShort + " [" + entry.side + "]" ),
                          tl.m_x + 14, rowY + 18, wPx - 28, rowH - 18 );

                // Draw port circles only on connected side(s) of each board entry
                const auto pIt = entryPortUsed.find( mod.id + ":" + entry.reference );
                const bool leftUsed = ( pIt != entryPortUsed.end() && pIt->second.first );
                const bool rightUsed = ( pIt != entryPortUsed.end() && pIt->second.second );
                gc->SetPen( wxPen( ink, 1.2 ) );
                if( leftUsed )
                {
                    gc->SetBrush( wxBrush( wxColour( 16, 185, 129 ) ) );
                    gc->DrawEllipse( tl.m_x - 5, ey - 5, 10, 10 );
                }
                if( rightUsed )
                {
                    gc->SetBrush( wxBrush( wxColour( 16, 185, 129 ) ) );
                    gc->DrawEllipse( tl.m_x + wPx - 5, ey - 5, 10, 10 );
                }
                if( !leftUsed && !rightUsed )
                {
                    gc->SetBrush( wxBrush( edge ) );
                    gc->DrawEllipse( tl.m_x + wPx - 4, ey - 4, 8, 8 );
                }
            }
        }

        // Distinguish the connection types by line style as well as color.
        for( size_t ci = 0; ci < sch.connections.size(); ++ci )
        {
            const auto& conn = sch.connections[ci];
            const auto* fMod = sch.FindModule( conn.from_module );
            const auto* tMod = sch.FindModule( conn.to_module );
            if( !fMod || !tMod )
                continue;

            size_t fIdx = 0, tIdx = 0;
            bool   fOk = false, tOk = false;
            for( size_t i = 0; i < fMod->entries.size(); ++i )
                if( fMod->entries[i].reference == conn.from_entry )
                {
                    fIdx = i;
                    fOk = true;
                }
            for( size_t i = 0; i < tMod->entries.size(); ++i )
                if( tMod->entries[i].reference == conn.to_entry )
                {
                    tIdx = i;
                    tOk = true;
                }
            if( !fOk || !tOk )
                continue;

            const bool sameColumn = std::abs( fMod->sch_x_mm - tMod->sch_x_mm ) < 20.0;
            const bool fromRight = sameColumn ? true : ( fMod->sch_x_mm <= tMod->sch_x_mm );
            const bool toRight = sameColumn ? true : !fromRight;
            const wxPoint2DDouble p1 = ToScreen( EntryPortMm( *fMod, fIdx, fromRight ).m_x,
                                                 EntryPortMm( *fMod, fIdx, fromRight ).m_y );
            const wxPoint2DDouble p2 = ToScreen( EntryPortMm( *tMod, tIdx, toRight ).m_x,
                                                 EntryPortMm( *tMod, tIdx, toRight ).m_y );

            const double midX = sameColumn
                                        ? ( std::max( p1.m_x, p2.m_x ) + 36.0 )
                                        : ( ( p1.m_x + p2.m_x ) * 0.5
                                            + ( static_cast<double>( ci ) - 1.0 ) * 12.0 );

            wxGraphicsPath path = gc->CreatePath();
            path.MoveToPoint( p1.m_x, p1.m_y );
            path.AddLineToPoint( midX, p1.m_y );
            path.AddLineToPoint( midX, p2.m_y );
            path.AddLineToPoint( p2.m_x, p2.m_y );

            const bool selected = ( conn.id == m_owner->m_selectedConnId );

            switch( conn.type )
            {
            case CONN_TYPE::DIRECT:
            {
                gc->SetPen( wxPen( wxColour( 5, 150, 105 ), selected ? 6.0 : 4.5 ) );
                gc->StrokePath( path );
                // Inner highlight line for bus look
                gc->SetPen( wxPen( wxColour( 167, 243, 208 ), 1.2 ) );
                gc->StrokePath( path );
                break;
            }
            case CONN_TYPE::WIRE:
            {
                wxPen pen( accent, selected ? 3.5 : 2.0 );
                gc->SetPen( pen );
                gc->StrokePath( path );
                break;
            }
            case CONN_TYPE::CABLE:
            {
                gc->SetPen( wxPen( wxColour( 217, 119, 6 ), selected ? 7.0 : 5.5 ) );
                gc->StrokePath( path );
                wxPen inner( wxColour( 254, 243, 199 ), 2.0, wxPENSTYLE_SHORT_DASH );
                gc->SetPen( inner );
                gc->StrokePath( path );
                break;
            }
            case CONN_TYPE::HARNESS:
            {
                gc->SetPen( wxPen( wxColour( 124, 58, 237 ), selected ? 8.0 : 6.5 ) );
                gc->StrokePath( path );
                wxPen band( wxColour( 237, 233, 254 ), 2.0, wxPENSTYLE_DOT_DASH );
                gc->SetPen( band );
                gc->StrokePath( path );
                break;
            }
            }

            const int errs = connErrCount[conn.id];
            wxString lbl = wxString::FromUTF8( conn.label.empty() ? conn.id : conn.label );

            if( errs )
                lbl += wxString::Format( _( " (%d ERC)" ), errs );

            gc->SetFont( badgeFont, errs ? danger : ink );
            double tw = 0, th = 0, desc = 0, ext = 0;
            gc->GetTextExtent( lbl, &tw, &th, &desc, &ext );
            const double available = sameColumn ? sz.x - midX - 16
                                                : std::abs( p1.m_x - p2.m_x ) - 14;
            if( available < 45 )
                continue;

            const double pillW = std::min( tw + 14, available );
            const double pillH = th + 8;

            double lx = midX;
            double ly = ( p1.m_y + p2.m_y ) * 0.5;
            if( sameColumn )
            {
                lx = midX + pillW * 0.5 + 8.0;
            }
            else if( std::abs( p1.m_y - p2.m_y ) < 26.0 )
            {
                lx = ( p1.m_x + p2.m_x ) * 0.5;
                ly = std::min( p1.m_y, p2.m_y ) - pillH * 0.5 - 8.0;
            }
            else
            {
                // Leave space between the label and each module.
                const double leftEdge = std::min( p1.m_x, p2.m_x );
                const double rightEdge = std::max( p1.m_x, p2.m_x );
                lx = ( leftEdge + rightEdge ) * 0.5;
                if( conn.type == CONN_TYPE::CABLE )
                    ly = p1.m_y - pillH * 0.5 - 6.0;
                else
                    ly = p2.m_y + pillH * 0.5 + 8.0;
            }
            lx = std::clamp( lx, pillW * 0.5 + 10.0, std::max( pillW * 0.5 + 10.0, sz.x - pillW * 0.5 - 12.0 ) );
            ly = std::clamp( ly, pillH * 0.5 + 10.0, std::max( pillH * 0.5 + 10.0, sz.y - 46.0 - pillH * 0.5 ) );

            gc->SetBrush( wxBrush( paper ) );
            gc->SetPen( wxPen( errs ? danger : edge, 1 ) );
            gc->DrawRectangle( lx - pillW * 0.5, ly - pillH * 0.5, pillW, pillH );
            drawText( lbl, lx - pillW * 0.5 + 7, ly - th * 0.5, pillW - 14, th );
        }
    }

    void OnLeftDown( wxMouseEvent& aEvent )
    {
        const wxPoint2DDouble w = ToWorld( aEvent.GetPosition() );
        auto&                 sch = m_owner->Schematic();

        m_draggingIdx = -1;
        for( size_t i = 0; i < sch.modules.size(); ++i )
        {
            const auto& m = sch.modules[i];
            const double h = ModuleHeightMm( m );
            if( w.m_x >= m.sch_x_mm && w.m_x <= m.sch_x_mm + m.sch_w_mm && w.m_y >= m.sch_y_mm
                && w.m_y <= m.sch_y_mm + h )
            {
                m_draggingIdx = static_cast<int>( i );
                m_dragOffX = w.m_x - m.sch_x_mm;
                m_dragOffY = w.m_y - m.sch_y_mm;
                m_owner->m_selectedModuleId = m.id;
                m_owner->m_selectedConnId.clear();
                m_owner->UpdateInspector();
                Refresh();
                return;
            }
        }
    }

    void OnLeftUp( wxMouseEvent& ) { m_draggingIdx = -1; }

    void OnMotion( wxMouseEvent& aEvent )
    {
        if( m_draggingIdx >= 0 && aEvent.Dragging() && aEvent.LeftIsDown()
            && static_cast<size_t>( m_draggingIdx ) < m_owner->Schematic().modules.size() )
        {
            const wxPoint2DDouble w = ToWorld( aEvent.GetPosition() );
            auto&                 m = m_owner->Schematic().modules[m_draggingIdx];
            m_fitted = false;
            m_owner->SetModified();
            m.sch_x_mm = std::round( ( w.m_x - m_dragOffX ) * 2.0 ) * 0.5;
            m.sch_y_mm = std::round( ( w.m_y - m_dragOffY ) * 2.0 ) * 0.5;
            Refresh();
        }
    }

    void OnWheel( wxMouseEvent& aEvent )
    {
        m_fitted = false;
        const wxPoint2DDouble cursor = ToWorld( aEvent.GetPosition() );
        const double factor = ( aEvent.GetWheelRotation() > 0 ) ? 1.12 : 0.89;
        m_zoom = std::clamp( m_zoom * factor, 0.1, 10.0 );
        m_panX = aEvent.GetX() - cursor.m_x * m_zoom;
        m_panY = aEvent.GetY() - cursor.m_y * m_zoom;
        Refresh();
    }

    MB_SCH_FRAME* m_owner = nullptr;
    bool          m_fitted = true;
    double        m_zoom = 3.8;
    double        m_panX = 24.0;
    double        m_panY = 24.0;
    int           m_draggingIdx = -1;
    double        m_dragOffX = 0.0;
    double        m_dragOffY = 0.0;
};

MB_SCH_FRAME::MB_SCH_FRAME( KICAD_MANAGER_FRAME* aParent ) :
        MB_FRAME( aParent, FRAME_MULTIBOARD_SCH, _( "Multi-Board System Schematic" ) )
{
    m_canvas = new MB_SCH_CANVAS( this, this );
    auto* rightPanel = new wxPanel( this );
    auto* rightSizer = new wxBoxSizer( wxVERTICAL );

    m_inspectorTitle = new wxStaticText( rightPanel, wxID_ANY, _( "System Overview" ) );
    wxFont tf = m_inspectorTitle->GetFont();
    tf.SetWeight( wxFONTWEIGHT_BOLD );
    tf.SetPointSize( tf.GetPointSize() + 1 );
    m_inspectorTitle->SetFont( tf );
    rightSizer->Add( m_inspectorTitle, 0, wxALL, 8 );

    m_inspectorDetails = new wxTextCtrl( rightPanel, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                         wxDefaultSize,
                                         wxTE_MULTILINE | wxTE_READONLY | wxTE_RICH2 );
    rightSizer->Add( m_inspectorDetails, 2, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8 );

    rightPanel->SetSizer( rightSizer );

    m_ercSummary = new wxListCtrl( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                   wxLC_REPORT | wxLC_SINGLE_SEL );
    m_ercSummary->InsertColumn( 0, _( "Severity" ), wxLIST_FORMAT_LEFT, FromDIP( 100 ) );
    m_ercSummary->InsertColumn( 1, _( "Rule" ), wxLIST_FORMAT_LEFT, FromDIP( 230 ) );
    m_ercSummary->InsertColumn( 2, _( "Details" ), wxLIST_FORMAT_LEFT, FromDIP( 660 ) );

    FinishLayout( m_canvas, rightPanel, m_ercSummary );
    RefreshAll();
}


void MB_SCH_FRAME::RunCommand( const TOOL_EVENT& aEvent )
{
    using namespace MB_ACTIONS;

    if( aEvent.IsAction( &addBoard ) )
        AddModule();
    else if( aEvent.IsAction( &addConnection ) )
        AddConnection();
    else if( aEvent.IsAction( &connections ) )
        OpenConnectionManager();
    else if( aEvent.IsAction( &importChanges ) )
        OpenEcoPreview( ECO_DIRECTION::IMPORT_FROM_CHILD );
    else if( aEvent.IsAction( &updateBoards ) )
        OpenEcoPreview( ECO_DIRECTION::UPDATE_CHILD_BOARD );
    else if( aEvent.IsAction( &runErc ) )
    {
        m_auimgr.GetPane( "Results" ).Show();
        m_auimgr.Update();
        RefreshAll();
    }
    else if( aEvent.IsAction( &assembly ) )
        OpenAssembly3D();
    else if( aEvent.IsAction( &ACTIONS::zoomFitScreen ) )
        m_canvas->FitView();
}


bool MB_SCH_FRAME::LoadFile( const std::filesystem::path& aPath )
{
    try
    {
        m_schematic = MB_SCHEMATIC::Load( aPath );
        m_filePath = std::filesystem::weakly_canonical( aPath );
        m_selectedModuleId.clear();
        m_selectedConnId.clear();
        if( !m_schematic.modules.empty() )
            m_selectedModuleId = m_schematic.modules.front().id;
        RefreshAll();
        CallAfter( [this]() { if( m_canvas ) m_canvas->FitView(); } );
        return true;
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Load Error" ), wxOK | wxICON_ERROR, this );
        return false;
    }
}

bool MB_SCH_FRAME::SaveFile( const std::filesystem::path& aPath )
{
    try
    {
        m_schematic.Save( aPath );
        m_filePath = aPath;
        SetStatusText( wxString::Format( _( "Saved %s" ), wxString::FromUTF8( aPath.string() ) ), 0 );
        return true;
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Save Error" ), wxOK | wxICON_ERROR, this );
        return false;
    }
}

void MB_SCH_FRAME::RefreshAll()
{
    m_violations = RunCrossBoardErc( m_schematic, true );
    UpdateInspector();

    m_ercSummary->DeleteAllItems();
    int errs = 0, warns = 0;
    for( size_t i = 0; i < m_violations.size(); ++i )
    {
        const auto& v = m_violations[i];
        if( v.severity == ERC_SEVERITY::ERR )
            ++errs;
        else if( v.severity == ERC_SEVERITY::WARNING )
            ++warns;
        long row = m_ercSummary->InsertItem(
                static_cast<long>( i ),
                wxString::FromUTF8( ErcSeverityToString( v.severity ) ).Upper() );
        m_ercSummary->SetItem( row, 1, wxString::FromUTF8( ErcCodeToString( v.code ) ) );
        m_ercSummary->SetItem( row, 2, wxString::FromUTF8( v.message ) );
        if( v.severity == ERC_SEVERITY::ERR )
            m_ercSummary->SetItemFont( row, GetFont().Bold() );
    }

    m_ercSummary->SetColumnWidth( 2, wxLIST_AUTOSIZE );
    m_ercSummary->SetColumnWidth( 2, std::max( FromDIP( 620 ), m_ercSummary->GetColumnWidth( 2 ) ) );

    SetStatusText( wxString::Format( _( "Modules: %zu  |  Connections: %zu  |  ERC: %d errors, %d warnings" ),
                                     m_schematic.modules.size(), m_schematic.connections.size(),
                                     errs, warns ),
                   0 );
    if( m_canvas )
        m_canvas->Refresh();
}

void MB_SCH_FRAME::UpdateInspector()
{
    std::ostringstream oss;
    if( const auto* mod = m_schematic.FindModule( m_selectedModuleId ) )
    {
        m_inspectorTitle->SetLabelText(
                wxString::Format( _( "Board Module: %s" ), wxString::FromUTF8( mod->id ) ) );
        oss << "Title: " << mod->title << "\n";
        oss << "Project: " << mod->project_path << "\n";
        oss << "PCB: " << mod->pcb_path << "\n";
        oss << "Dimensions: " << mod->board_w_mm << " x " << mod->board_h_mm << " x "
            << mod->board_thickness_mm << " mm\n";
        oss << "Discovered Board Entries (" << mod->entries.size() << "):\n";
        for( const auto& e : mod->entries )
        {
            oss << "\n[" << e.reference << "] " << e.value << " (" << e.pins.size() << "P, "
                << e.side << " @ " << e.x_mm << "," << e.y_mm << "mm)\n";
            for( size_t pi = 0; pi < e.pins.size(); ++pi )
            {
                const auto& p = e.pins[pi];
                oss << "  " << p.number << ":" << ( p.net_name.empty() ? "NC" : p.net_name );
                if( pi % 2 == 1 || pi + 1 == e.pins.size() )
                    oss << "\n";
            }
        }
    }
    else
    {
        m_inspectorTitle->SetLabel( _( "Multi-Board System Overview" ) );
        oss << "Title: " << m_schematic.title << "\n";
        oss << "Modules: " << m_schematic.modules.size() << "\n";
        oss << "Connections: " << m_schematic.connections.size() << "\n";
    }
    m_inspectorDetails->ChangeValue( wxString::FromUTF8( oss.str() ) );
    m_inspectorTitle->GetParent()->Layout();
}

void MB_SCH_FRAME::OpenConnectionManager()
{
    DIALOG_MB_CONNECTION_MANAGER dlg( this );
    dlg.ShowModal();
    if( dlg.WasModified() )
        SetModified();
    RefreshAll();
}

void MB_SCH_FRAME::OpenEcoPreview( ECO_DIRECTION aDirection )
{
    DIALOG_MB_CONNECTION_MANAGER mgr( this );
    mgr.ShowEcoPreview( aDirection );
    if( mgr.WasModified() )
        SetModified();
    RefreshAll();
}

void MB_SCH_FRAME::ApplyImportEcoAndShowManager()
{
    auto actions = ComputeImportEco( m_schematic );
    if( !actions.empty() && ApplyEcoActions( m_schematic, actions ).applied_count > 0 )
        SetModified();
    RefreshAll();
    OpenConnectionManager();
}

void MB_SCH_FRAME::OpenAssembly3D()
{
    std::filesystem::path asmPath;
    if( !m_schematic.assembly_path.empty() )
        asmPath = m_schematic.ResolvePath( m_schematic.assembly_path );

    m_manager->OpenMultiBoardAssembly( wxString::FromUTF8( asmPath.string() ) );
}

void MB_SCH_FRAME::AddModule()
{
    wxFileDialog dlg( this, _( "Select Child Board Project or PCB" ), wxEmptyString, wxEmptyString,
                      _( "KiCad Board/Project (*.kicad_pcb;*.kicad_pro)|*.kicad_pcb;*.kicad_pro" ),
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() != wxID_OK )
        return;

    MB_MODULE mod;

    try
    {
        mod = DiscoverChildModule( dlg.GetPath().ToStdString(), m_schematic.base_dir );
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Add Child Board" ), wxOK | wxICON_ERROR, this );
        return;
    }

    if( m_schematic.FindModule( mod.id ) )
    {
        wxMessageBox( _( "A board with this identifier is already in the schematic." ),
                      _( "Add Child Board" ), wxOK | wxICON_WARNING, this );
        return;
    }

    mod.sch_x_mm = 20.0 + static_cast<double>( m_schematic.modules.size() ) * 115.0;
    mod.sch_y_mm = 25.0;
    m_selectedModuleId = mod.id;
    SetModified();
    m_schematic.modules.push_back( std::move( mod ) );
    RefreshAll();
    m_canvas->FitView();
}

namespace
{
class DIALOG_MB_CONNECTION : public DIALOG_SHIM
{
public:
    DIALOG_MB_CONNECTION( wxWindow* aParent, const MB_SCHEMATIC& aSchematic,
                          const std::string& aSelected );

    bool TransferDataFromWindow() override;
    MB_CONNECTION GetConnection() const { return m_connection; }

private:
    void PopulateEntries( wxChoice* aModChoice, wxChoice* aEntryChoice )
    {
        aEntryChoice->Clear();
        const int sel = aModChoice->GetSelection();
        if( sel < 0 || static_cast<size_t>( sel ) >= m_schematic.modules.size() )
            return;
        for( const auto& entry : m_schematic.modules[sel].entries )
        {
            aEntryChoice->Append( wxString::Format( "%s (%zu pins)",
                                                    wxString::FromUTF8( entry.reference ),
                                                    entry.pins.size() ) );
        }
        if( aEntryChoice->GetCount() > 0 )
            aEntryChoice->SetSelection( 0 );
    }

    const MB_SCHEMATIC& m_schematic;
    MB_CONNECTION       m_connection;
    wxChoice*           m_fromModChoice;
    wxChoice*           m_fromEntryChoice;
    wxChoice*           m_toModChoice;
    wxChoice*           m_toEntryChoice;
    wxChoice*           m_typeChoice;
    wxTextCtrl*         m_labelCtrl;
};


DIALOG_MB_CONNECTION::DIALOG_MB_CONNECTION( wxWindow* aParent, const MB_SCHEMATIC& aSchematic,
                                            const std::string& aSelected ) :
        DIALOG_SHIM( aParent, wxID_ANY, _( "Add Multi-Board Connection" ), wxDefaultPosition,
                     wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER ),
        m_schematic( aSchematic )
{
    auto* root = new wxBoxSizer( wxVERTICAL );
    auto* grid = new wxFlexGridSizer( 2, 8, 10 );
    grid->AddGrowableCol( 1, 1 );

    m_fromModChoice = new wxChoice( this, wxID_ANY );
    m_fromEntryChoice = new wxChoice( this, wxID_ANY );
    m_toModChoice = new wxChoice( this, wxID_ANY );
    m_toEntryChoice = new wxChoice( this, wxID_ANY );
    m_typeChoice = new wxChoice( this, wxID_ANY );
    m_labelCtrl = new wxTextCtrl( this, wxID_ANY );

    int defaultFrom = 0;
    for( size_t i = 0; i < m_schematic.modules.size(); ++i )
    {
        const auto& m = m_schematic.modules[i];
        const wxString label = wxString::FromUTF8( m.title.empty() ? m.id : ( m.id + " — " + m.title ) );
        m_fromModChoice->Append( label );
        m_toModChoice->Append( label );
        if( m.id == aSelected )
            defaultFrom = static_cast<int>( i );
    }
    const int defaultTo = ( defaultFrom == 0 ) ? 1 : 0;
    m_fromModChoice->SetSelection( defaultFrom );
    m_toModChoice->SetSelection( defaultTo );

    m_typeChoice->Append( _( "Direct (Board-to-Board)" ) );
    m_typeChoice->Append( _( "Wire" ) );
    m_typeChoice->Append( _( "Cable" ) );
    m_typeChoice->Append( _( "Harness" ) );
    m_typeChoice->SetSelection( 0 );

    PopulateEntries( m_fromModChoice, m_fromEntryChoice );
    PopulateEntries( m_toModChoice, m_toEntryChoice );

    m_fromModChoice->Bind( wxEVT_CHOICE, [this]( wxCommandEvent& )
                         { PopulateEntries( m_fromModChoice, m_fromEntryChoice ); } );
    m_toModChoice->Bind( wxEVT_CHOICE, [this]( wxCommandEvent& )
                       { PopulateEntries( m_toModChoice, m_toEntryChoice ); } );

    grid->Add( new wxStaticText( this, wxID_ANY, _( "From Board:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_fromModChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "From Connector:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_fromEntryChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "To Board:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_toModChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "To Connector:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_toEntryChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "Connection Type:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_typeChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( this, wxID_ANY, _( "Label (optional):" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( m_labelCtrl, 1, wxEXPAND );

    root->Add( grid, 1, wxEXPAND | wxALL, 12 );
    root->Add( CreateStdDialogButtonSizer( wxOK | wxCANCEL ), 0,
               wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
    SetSizer( root );
    m_fromModChoice->SetMinSize( FromDIP( wxSize( 320, -1 ) ) );
    SetupStandardButtons( { { wxID_OK, _( "Add" ) } } );
    finishDialogSettings();
}


bool DIALOG_MB_CONNECTION::TransferDataFromWindow()
{
    if( !DIALOG_SHIM::TransferDataFromWindow() )
        return false;

    if( m_fromEntryChoice->GetSelection() == wxNOT_FOUND || m_toEntryChoice->GetSelection() == wxNOT_FOUND )
    {
        wxMessageBox( _( "Select a connector on each board." ), GetTitle(), wxOK | wxICON_WARNING, this );
        return false;
    }

    if( m_fromModChoice->GetSelection() == m_toModChoice->GetSelection()
        && m_fromEntryChoice->GetSelection() == m_toEntryChoice->GetSelection() )
    {
        wxMessageBox( _( "Cannot connect a connector to itself." ), GetTitle(),
                      wxOK | wxICON_WARNING, this );
        m_toEntryChoice->SetFocus();
        return false;
    }

    const int fmIdx = m_fromModChoice->GetSelection();
    const int tmIdx = m_toModChoice->GetSelection();
    const int feIdx = m_fromEntryChoice->GetSelection();
    const int teIdx = m_toEntryChoice->GetSelection();

    const auto& m0 = m_schematic.modules[fmIdx];
    const auto& m1 = m_schematic.modules[tmIdx];
    const auto& e0 = m0.entries[feIdx];
    const auto& e1 = m1.entries[teIdx];

    size_t nextNum = m_schematic.connections.size() + 1;
    std::string newId;

    do
    {
        newId = "CONN_" + std::to_string( nextNum++ );
    } while( m_schematic.FindConnection( newId ) );

    MB_CONNECTION& conn = m_connection;
    conn.id = newId;
    const std::string customLabel = m_labelCtrl->GetValue().Trim().Trim( false ).ToStdString();
    conn.label = customLabel.empty() ? ( e0.reference + "_TO_" + e1.reference ) : customLabel;
    switch( m_typeChoice->GetSelection() )
    {
    case 1: conn.type = CONN_TYPE::WIRE; break;
    case 2: conn.type = CONN_TYPE::CABLE; break;
    case 3: conn.type = CONN_TYPE::HARNESS; break;
    default: conn.type = CONN_TYPE::DIRECT; break;
    }
    conn.from_module = m0.id;
    conn.from_entry = e0.reference;
    conn.to_module = m1.id;
    conn.to_entry = e1.reference;
    conn.pin_mappings = AutoMapEntryPins( e0, e1 );
    return true;
}
} // namespace


void MB_SCH_FRAME::AddConnection()
{
    if( m_schematic.modules.size() < 2 )
    {
        wxMessageBox( _( "Add at least two child board modules before wiring a connection." ),
                      _( "Add Connection" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    DIALOG_MB_CONNECTION dlg( this, m_schematic, m_selectedModuleId );

    if( dlg.ShowModal() != wxID_OK )
        return;

    MB_CONNECTION conn = dlg.GetConnection();
    m_selectedConnId = conn.id;
    SetModified();
    m_schematic.connections.push_back( std::move( conn ) );
    RefreshAll();
}

} // namespace MULTIBOARD
