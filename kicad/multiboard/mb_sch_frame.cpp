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
#include "mb_asm_frame.h"

#include <multiboard/mb_discovery.h>
#include <multiboard/mb_eco.h>

#include <wx/button.h>
#include <wx/choice.h>
#include <wx/choicdlg.h>
#include <wx/dcbuffer.h>
#include <wx/dialog.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>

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
    }

    void FitView()
    {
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
        m_zoom = std::clamp( std::min( cw / bw, ch / bh ), 1.4, 5.5 );
        m_panX = ( sz.x - bw * m_zoom ) * 0.5 - minX * m_zoom;
        m_panY = ( sz.y - 46.0 - bh * m_zoom ) * 0.5 - minY * m_zoom;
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

        // Background
        gc->SetBrush( wxBrush( wxColour( 248, 250, 252 ) ) );
        gc->SetPen( *wxTRANSPARENT_PEN );
        gc->DrawRectangle( 0, 0, sz.x, sz.y );

        // Engineering grid (10mm)
        const double stepPx = 10.0 * m_zoom;
        if( stepPx >= 12.0 )
        {
            gc->SetPen( wxPen( wxColour( 226, 232, 240 ), 1 ) );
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
            if( !v.connection_id.empty() )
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

        // 1. Draw child board module blocks
        wxFont titleFont( 10, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont subFont( 8, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL );
        wxFont entryFont( 9, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont badgeFont( 8, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );

        for( const auto& mod : sch.modules )
        {
            const double          hMm = ModuleHeightMm( mod );
            const wxPoint2DDouble tl = ToScreen( mod.sch_x_mm, mod.sch_y_mm );
            const double          wPx = mod.sch_w_mm * m_zoom;
            const double          hPx = hMm * m_zoom;
            const double          hdrH = std::max( 34.0, 11.5 * m_zoom );
            const bool            selected = ( mod.id == m_owner->m_selectedModuleId );

            // Subtle drop shadow
            gc->SetBrush( wxBrush( wxColour( 15, 23, 42, 24 ) ) );
            gc->SetPen( *wxTRANSPARENT_PEN );
            gc->DrawRoundedRectangle( tl.m_x + 4, tl.m_y + 4, wPx, hPx, 6 );

            // Card body
            gc->SetBrush( wxBrush( *wxWHITE ) );
            gc->SetPen( wxPen( selected ? wxColour( 37, 99, 235 ) : wxColour( 100, 116, 139 ),
                               selected ? 2.5 : 1.5 ) );
            gc->DrawRoundedRectangle( tl.m_x, tl.m_y, wPx, hPx, 6 );

            // Header bar
            gc->SetBrush( wxBrush( selected ? wxColour( 30, 64, 175 ) : wxColour( 30, 41, 59 ) ) );
            gc->SetPen( *wxTRANSPARENT_PEN );
            gc->DrawRoundedRectangle( tl.m_x, tl.m_y, wPx, hdrH, 6 );
            gc->DrawRectangle( tl.m_x, tl.m_y + hdrH - 6, wPx, 6 );

            // Header title & subtitle
            gc->SetFont( titleFont, *wxWHITE );
            const wxString modTitle =
                    wxString::FromUTF8( mod.title.empty() ? mod.id : mod.title );
            gc->DrawText( modTitle, tl.m_x + 10, tl.m_y + 5 );

            gc->SetFont( subFont, wxColour( 203, 213, 225 ) );
            const wxString dims = wxString::Format(
                    "%s  |  %.0fx%.0fmm",
                    wxString::FromUTF8( std::filesystem::path( mod.pcb_path ).filename().string() ),
                    mod.board_w_mm, mod.board_h_mm );
            gc->DrawText( dims, tl.m_x + 10, tl.m_y + 21 );

            if( modStale[mod.id] )
            {
                gc->SetBrush( wxBrush( wxColour( 245, 158, 11 ) ) );
                gc->DrawRoundedRectangle( tl.m_x + wPx - 54, tl.m_y + 7, 46, 18, 4 );
                gc->SetFont( badgeFont, wxColour( 15, 23, 42 ) );
                gc->DrawText( "STALE", tl.m_x + wPx - 48, tl.m_y + 9 );
            }

            // Board Entries
            for( size_t ei = 0; ei < mod.entries.size(); ++ei )
            {
                const auto& entry = mod.entries[ei];
                const double ey = tl.m_y + ( 22.0 + static_cast<double>( ei ) * 15.0 ) * m_zoom;
                const double rowH = std::max( 26.0, 11.0 * m_zoom );
                const double rowY = ey - rowH * 0.5;

                // Entry pill box
                gc->SetBrush( wxBrush( wxColour( 241, 245, 249 ) ) );
                gc->SetPen( wxPen( wxColour( 148, 163, 184 ), 1 ) );
                gc->DrawRoundedRectangle( tl.m_x + 8, rowY, wPx - 16, rowH, 4 );

                // Connector ref & pin count
                gc->SetFont( entryFont, wxColour( 15, 23, 42 ) );
                gc->DrawText( wxString::Format( "%s (%zuP)", wxString::FromUTF8( entry.reference ),
                                                entry.pins.size() ),
                              tl.m_x + 14, rowY + 3 );

                // Short footprint / value + side
                std::string fpShort = entry.value.empty() ? entry.footprint : entry.value;
                if( fpShort.size() > 24 )
                    fpShort = fpShort.substr( 0, 23 ) + "...";
                gc->SetFont( subFont, wxColour( 71, 85, 105 ) );
                gc->DrawText( wxString::FromUTF8( fpShort + " [" + entry.side + "]" ),
                              tl.m_x + 14, rowY + 16 );

                // Draw port circles only on connected side(s) of each board entry
                const auto pIt = entryPortUsed.find( mod.id + ":" + entry.reference );
                const bool leftUsed = ( pIt != entryPortUsed.end() && pIt->second.first );
                const bool rightUsed = ( pIt != entryPortUsed.end() && pIt->second.second );
                gc->SetPen( wxPen( wxColour( 15, 23, 42 ), 1.2 ) );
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
                    gc->SetBrush( wxBrush( wxColour( 148, 163, 184 ) ) );
                    gc->DrawEllipse( tl.m_x + wPx - 4, ey - 4, 8, 8 );
                }
            }
        }

        // 2. Draw connections between board entries with visually distinct styles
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
                wxPen pen( wxColour( 37, 99, 235 ), selected ? 3.5 : 2.0 );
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

            // Connection label pill — offset off horizontal wires and clamped inside canvas
            const wxString lbl = wxString::Format(
                    "%s [%s] %zuP",
                    wxString::FromUTF8( conn.label.empty() ? conn.id : conn.label ),
                    wxString::FromUTF8( ConnTypeToString( conn.type ) ).Upper(),
                    conn.pin_mappings.size() );

            gc->SetFont( badgeFont, wxColour( 15, 23, 42 ) );
            double tw = 0, th = 0, desc = 0, ext = 0;
            gc->GetTextExtent( lbl, &tw, &th, &desc, &ext );
            const double pillW = tw + 14;
            const double pillH = th + 8;

            double lx = midX;
            double ly = ( p1.m_y + p2.m_y ) * 0.5;
            if( sameColumn )
            {
                lx = midX + pillW * 0.5 + 8.0;
            }
            else if( std::abs( p1.m_y - p2.m_y ) < 26.0 )
            {
                // Place cleanly above horizontal wire instead of sitting on top of the line
                ly = std::min( p1.m_y, p2.m_y ) - pillH * 0.5 - 8.0;
            }
            else
            {
                // Keep Cable/Harness pills well clear of the right-hand module card
                const double leftEdge = std::min( p1.m_x, p2.m_x );
                const double rightEdge = std::max( p1.m_x, p2.m_x );
                lx = std::min( ( leftEdge + rightEdge ) * 0.5, rightEdge - pillW * 0.5 - 12.0 );
                if( conn.type == CONN_TYPE::CABLE )
                    ly = p1.m_y - pillH * 0.5 - 6.0;
                else
                    ly = p2.m_y + pillH * 0.5 + 8.0;
            }
            lx = std::clamp( lx, pillW * 0.5 + 10.0, std::max( pillW * 0.5 + 10.0, sz.x - pillW * 0.5 - 12.0 ) );
            ly = std::clamp( ly, pillH * 0.5 + 10.0, std::max( pillH * 0.5 + 10.0, sz.y - 46.0 - pillH * 0.5 ) );

            const int errs = connErrCount[conn.id];
            gc->SetBrush( wxBrush( errs > 0 ? wxColour( 254, 226, 226 ) : *wxWHITE ) );
            gc->SetPen( wxPen( errs > 0 ? wxColour( 220, 38, 38 ) : wxColour( 100, 116, 139 ), 1.4 ) );
            gc->DrawRoundedRectangle( lx - pillW * 0.5, ly - pillH * 0.5, pillW, pillH, 4 );
            gc->SetFont( badgeFont, errs > 0 ? wxColour( 153, 27, 27 ) : wxColour( 15, 23, 42 ) );
            gc->DrawText( lbl, lx - tw * 0.5, ly - th * 0.5 );

            if( errs > 0 )
            {
                const wxString errTxt = wxString::Format( "! %d ERC", errs );
                double         ew = 0, eh = 0;
                gc->GetTextExtent( errTxt, &ew, &eh, &desc, &ext );
                gc->SetBrush( wxBrush( wxColour( 220, 38, 38 ) ) );
                gc->SetPen( *wxTRANSPARENT_PEN );
                gc->DrawRoundedRectangle( lx - ( ew + 10 ) * 0.5, ly + pillH * 0.5 + 2, ew + 10,
                                          eh + 4, 3 );
                gc->SetFont( badgeFont, *wxWHITE );
                gc->DrawText( errTxt, lx - ew * 0.5, ly + pillH * 0.5 + 4 );
            }
        }

        // 3. Legend bar at bottom
        const double legY = sz.y - 34;
        gc->SetBrush( wxBrush( wxColour( 255, 255, 255, 235 ) ) );
        gc->SetPen( wxPen( wxColour( 203, 213, 225 ), 1 ) );
        gc->DrawRoundedRectangle( 12, legY, 540, 26, 5 );

        struct LEG
        {
            const char* label;
            wxColour    col;
            double      width;
        };
        const LEG items[] = {
            { "Direct (Board-to-Board)", wxColour( 5, 150, 105 ), 4.5 },
            { "Wire", wxColour( 37, 99, 235 ), 2.0 },
            { "Cable", wxColour( 217, 119, 6 ), 5.0 },
            { "Harness", wxColour( 124, 58, 237 ), 6.0 }
        };
        double lx = 24;
        gc->SetFont( subFont, wxColour( 30, 41, 59 ) );
        for( const auto& it : items )
        {
            gc->SetPen( wxPen( it.col, it.width ) );
            gc->StrokeLine( lx, legY + 13, lx + 22, legY + 13 );
            gc->DrawText( it.label, lx + 28, legY + 6 );
            double tw = 0, th = 0;
            gc->GetTextExtent( it.label, &tw, &th );
            lx += tw + 46;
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
        if( m_draggingIdx >= 0 && aEvent.Dragging() )
        {
            const wxPoint2DDouble w = ToWorld( aEvent.GetPosition() );
            auto&                 m = m_owner->Schematic().modules[m_draggingIdx];
            m.sch_x_mm = std::round( ( w.m_x - m_dragOffX ) * 2.0 ) * 0.5;
            m.sch_y_mm = std::round( ( w.m_y - m_dragOffY ) * 2.0 ) * 0.5;
            Refresh();
        }
    }

    void OnWheel( wxMouseEvent& aEvent )
    {
        const double factor = ( aEvent.GetWheelRotation() > 0 ) ? 1.12 : 0.89;
        m_zoom = std::clamp( m_zoom * factor, 1.0, 10.0 );
        Refresh();
    }

    MB_SCH_FRAME* m_owner = nullptr;
    double        m_zoom = 3.8;
    double        m_panX = 24.0;
    double        m_panY = 24.0;
    int           m_draggingIdx = -1;
    double        m_dragOffX = 0.0;
    double        m_dragOffY = 0.0;
};

MB_SCH_FRAME::MB_SCH_FRAME( wxWindow* aParent, const std::filesystem::path& aFilePath ) :
        wxFrame( aParent, wxID_ANY, _( "KiCad Multi-Board System Schematic Editor" ),
                 wxDefaultPosition, wxSize( 1340, 820 ) )
{
    auto* menuBar = new wxMenuBar();
    auto* fileMenu = new wxMenu();
    auto* miOpen = fileMenu->Append( wxID_OPEN, _( "&Open Multi-Board Schematic...\tCtrl+O" ) );
    auto* miSave = fileMenu->Append( wxID_SAVE, _( "&Save\tCtrl+S" ) );
    fileMenu->AppendSeparator();
    auto* miClose = fileMenu->Append( wxID_CLOSE, _( "&Close\tCtrl+W" ) );
    auto* toolsMenu = new wxMenu();
    auto* miAddMod = toolsMenu->Append( wxID_ANY, _( "Add &Child Board Module..." ) );
    auto* miAddConn = toolsMenu->Append( wxID_ANY, _( "Add &Connection..." ) );
    toolsMenu->AppendSeparator();
    auto* miConnMgr = toolsMenu->Append( wxID_ANY, _( "Connection &Manager...\tCtrl+M" ) );
    auto* miImpEco = toolsMenu->Append( wxID_ANY, _( "&Import Changes from Child Boards (ECO)..." ) );
    auto* miPushEco = toolsMenu->Append( wxID_ANY, _( "&Update Child Boards (ECO)..." ) );
    auto* miErc = toolsMenu->Append( wxID_ANY, _( "Run Cross-Board &ERC\tF8" ) );
    toolsMenu->AppendSeparator();
    auto* miAsm = toolsMenu->Append( wxID_ANY, _( "Open &3D Assembly..." ) );
    auto* miFit = toolsMenu->Append( wxID_ANY, _( "&Fit View\tHome" ) );
    menuBar->Append( fileMenu, _( "&File" ) );
    menuBar->Append( toolsMenu, _( "&Tools" ) );
    SetMenuBar( menuBar );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnOpen, this, miOpen->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnSave, this, miSave->GetId() );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { Close(); }, miClose->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnAddModule, this, miAddMod->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnAddConnection, this, miAddConn->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnConnectionManager, this, miConnMgr->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnImportEco, this, miImpEco->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnPushEco, this, miPushEco->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnRunErc, this, miErc->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnOpenAssembly3D, this, miAsm->GetId() );
    Bind( wxEVT_MENU, &MB_SCH_FRAME::OnFitView, this, miFit->GetId() );

    auto* root = new wxBoxSizer( wxVERTICAL );

    // Top toolbar strip
    auto* bar = new wxPanel( this );
    bar->SetBackgroundColour( wxColour( 30, 41, 59 ) );
    auto* barSizer = new wxBoxSizer( wxHORIZONTAL );

    auto addBtn = [&]( const wxString& label, void ( MB_SCH_FRAME::*fn )( wxCommandEvent& ) )
    {
        auto* b = new wxButton( bar, wxID_ANY, label );
        b->Bind( wxEVT_BUTTON, fn, this );
        barSizer->Add( b, 0, wxALL | wxALIGN_CENTER_VERTICAL, 4 );
        return b;
    };

    addBtn( _( "Open..." ), &MB_SCH_FRAME::OnOpen );
    addBtn( _( "Save" ), &MB_SCH_FRAME::OnSave );
    addBtn( _( "+ Child Board" ), &MB_SCH_FRAME::OnAddModule );
    addBtn( _( "+ Connection" ), &MB_SCH_FRAME::OnAddConnection );
    addBtn( _( "Connection Manager" ), &MB_SCH_FRAME::OnConnectionManager );
    addBtn( _( "Import ECO" ), &MB_SCH_FRAME::OnImportEco );
    addBtn( _( "Update Children ECO" ), &MB_SCH_FRAME::OnPushEco );
    addBtn( _( "Run ERC" ), &MB_SCH_FRAME::OnRunErc );
    addBtn( _( "3D Assembly" ), &MB_SCH_FRAME::OnOpenAssembly3D );
    addBtn( _( "Fit View" ), &MB_SCH_FRAME::OnFitView );

    bar->SetSizer( barSizer );
    root->Add( bar, 0, wxEXPAND );

    // Main splitter: Left schematic canvas, Right Inspector + ERC list
    auto* split = new wxSplitterWindow( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                        wxSP_LIVE_UPDATE | wxSP_3DSASH );
    m_canvas = new MB_SCH_CANVAS( split, this );

    auto* rightPanel = new wxPanel( split );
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

    auto* ercBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel, _( "Cross-Board ERC Summary" ) );
    m_ercSummary = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                   wxLC_REPORT | wxLC_SINGLE_SEL );
    m_ercSummary->InsertColumn( 0, _( "Sev" ), wxLIST_FORMAT_LEFT, 58 );
    m_ercSummary->InsertColumn( 1, _( "Rule" ), wxLIST_FORMAT_LEFT, 130 );
    m_ercSummary->InsertColumn( 2, _( "Details" ), wxLIST_FORMAT_LEFT, 220 );
    ercBox->Add( m_ercSummary, 1, wxEXPAND | wxALL, 4 );
    rightSizer->Add( ercBox, 2, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 8 );

    rightPanel->SetSizer( rightSizer );

    split->SplitVertically( m_canvas, rightPanel, 930 );
    split->SetMinimumPaneSize( 320 );
    root->Add( split, 1, wxEXPAND );

    SetSizer( root );
    CreateStatusBar( 2 );

    if( !aFilePath.empty() && std::filesystem::exists( aFilePath ) )
        LoadFile( aFilePath );
    else
        RefreshAll();
}

bool MB_SCH_FRAME::LoadFile( const std::filesystem::path& aPath )
{
    try
    {
        m_schematic = MB_SCHEMATIC::Load( aPath );
        m_filePath = std::filesystem::weakly_canonical( aPath );
        SetTitle( wxString::Format( _( "Multi-Board System Schematic — %s" ),
                                    wxString::FromUTF8( m_filePath.filename().string() ) ) );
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
            m_ercSummary->SetItemTextColour( row, wxColour( 185, 28, 28 ) );
        else
            m_ercSummary->SetItemTextColour( row, wxColour( 180, 83, 9 ) );
    }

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
        m_inspectorTitle->SetLabel(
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
    m_inspectorDetails->SetValue( wxString::FromUTF8( oss.str() ) );
}

void MB_SCH_FRAME::OpenConnectionManager()
{
    DIALOG_MB_CONNECTION_MANAGER dlg( this, m_schematic );
    dlg.ShowModal();
    RefreshAll();
}

void MB_SCH_FRAME::OpenEcoPreview( ECO_DIRECTION aDirection )
{
    DIALOG_MB_CONNECTION_MANAGER mgr( this, m_schematic );
    mgr.ShowEcoPreview( aDirection );
    RefreshAll();
}

void MB_SCH_FRAME::ApplyImportEcoAndShowManager()
{
    auto actions = ComputeImportEco( m_schematic );
    if( !actions.empty() )
        ApplyEcoActions( m_schematic, actions );
    RefreshAll();
    OpenConnectionManager();
}

void MB_SCH_FRAME::OpenAssembly3D()
{
    std::filesystem::path asmPath;
    if( !m_schematic.assembly_path.empty() )
        asmPath = m_schematic.ResolvePath( m_schematic.assembly_path );

    auto* frame = new MB_ASM_FRAME( this, asmPath );
    frame->Show();
}

void MB_SCH_FRAME::OnOpen( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Open Multi-Board Schematic" ), wxEmptyString, wxEmptyString,
                      _( "Multi-Board Schematic (*.kicad_mbsch)|*.kicad_mbsch|All files|*.*" ),
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() == wxID_OK )
        LoadFile( dlg.GetPath().ToStdString() );
}

void MB_SCH_FRAME::OnSave( wxCommandEvent& )
{
    if( m_filePath.empty() )
    {
        wxFileDialog dlg( this, _( "Save Multi-Board Schematic" ), wxEmptyString,
                          "system.kicad_mbsch",
                          _( "Multi-Board Schematic (*.kicad_mbsch)|*.kicad_mbsch" ),
                          wxFD_SAVE | wxFD_OVERWRITE_PROMPT );
        if( dlg.ShowModal() != wxID_OK )
            return;
        m_filePath = dlg.GetPath().ToStdString();
    }
    SaveFile( m_filePath );
}

void MB_SCH_FRAME::OnAddModule( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Select Child Board Project or PCB" ), wxEmptyString, wxEmptyString,
                      _( "KiCad Board/Project (*.kicad_pcb;*.kicad_pro)|*.kicad_pcb;*.kicad_pro" ),
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() != wxID_OK )
        return;

    MB_MODULE mod = DiscoverChildModule( dlg.GetPath().ToStdString(), m_schematic.base_dir );
    mod.sch_x_mm = 20.0 + static_cast<double>( m_schematic.modules.size() ) * 115.0;
    mod.sch_y_mm = 25.0;
    m_selectedModuleId = mod.id;
    m_schematic.modules.push_back( std::move( mod ) );
    RefreshAll();
    m_canvas->FitView();
}

void MB_SCH_FRAME::OnAddConnection( wxCommandEvent& )
{
    if( m_schematic.modules.size() < 2 )
    {
        wxMessageBox( _( "Add at least two child board modules before wiring a connection." ),
                      _( "Add Connection" ), wxOK | wxICON_INFORMATION, this );
        return;
    }

    wxDialog dlg( this, wxID_ANY, _( "Add Multi-Board Connection" ), wxDefaultPosition,
                  wxDefaultSize, wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER );
    auto* root = new wxBoxSizer( wxVERTICAL );
    auto* grid = new wxFlexGridSizer( 2, 8, 10 );
    grid->AddGrowableCol( 1, 1 );

    auto* fromModChoice = new wxChoice( &dlg, wxID_ANY );
    auto* fromEntryChoice = new wxChoice( &dlg, wxID_ANY );
    auto* toModChoice = new wxChoice( &dlg, wxID_ANY );
    auto* toEntryChoice = new wxChoice( &dlg, wxID_ANY );
    auto* typeChoice = new wxChoice( &dlg, wxID_ANY );
    auto* labelCtrl = new wxTextCtrl( &dlg, wxID_ANY );

    int defaultFrom = 0;
    for( size_t i = 0; i < m_schematic.modules.size(); ++i )
    {
        const auto& m = m_schematic.modules[i];
        const wxString label = wxString::FromUTF8( m.title.empty() ? m.id : ( m.id + " — " + m.title ) );
        fromModChoice->Append( label );
        toModChoice->Append( label );
        if( m.id == m_selectedModuleId )
            defaultFrom = static_cast<int>( i );
    }
    const int defaultTo = ( defaultFrom == 0 ) ? 1 : 0;
    fromModChoice->SetSelection( defaultFrom );
    toModChoice->SetSelection( defaultTo );

    typeChoice->Append( _( "Direct (Board-to-Board)" ) );
    typeChoice->Append( _( "Wire" ) );
    typeChoice->Append( _( "Cable" ) );
    typeChoice->Append( _( "Harness" ) );
    typeChoice->SetSelection( 0 );

    auto populateEntries = [&]( wxChoice* aModChoice, wxChoice* aEntryChoice )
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
    };

    populateEntries( fromModChoice, fromEntryChoice );
    populateEntries( toModChoice, toEntryChoice );

    fromModChoice->Bind( wxEVT_CHOICE, [&]( wxCommandEvent& )
                         { populateEntries( fromModChoice, fromEntryChoice ); } );
    toModChoice->Bind( wxEVT_CHOICE, [&]( wxCommandEvent& )
                       { populateEntries( toModChoice, toEntryChoice ); } );

    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "From Board:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( fromModChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "From Connector:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( fromEntryChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "To Board:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( toModChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "To Connector:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( toEntryChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "Connection Type:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( typeChoice, 1, wxEXPAND );
    grid->Add( new wxStaticText( &dlg, wxID_ANY, _( "Label (optional):" ) ), 0, wxALIGN_CENTER_VERTICAL );
    grid->Add( labelCtrl, 1, wxEXPAND );

    root->Add( grid, 1, wxEXPAND | wxALL, 12 );
    root->Add( dlg.CreateStdDialogButtonSizer( wxOK | wxCANCEL ), 0,
               wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 10 );
    dlg.SetSizerAndFit( root );
    dlg.SetMinSize( wxSize( 440, dlg.GetSize().GetHeight() ) );
    dlg.CentreOnParent();

    if( dlg.ShowModal() != wxID_OK )
        return;

    const int fmIdx = fromModChoice->GetSelection();
    const int tmIdx = toModChoice->GetSelection();
    const int feIdx = fromEntryChoice->GetSelection();
    const int teIdx = toEntryChoice->GetSelection();

    if( fmIdx < 0 || tmIdx < 0 || feIdx < 0 || teIdx < 0 )
    {
        wxMessageBox( _( "Both selected modules must have at least one discovered connector entry." ),
                      _( "Add Connection" ), wxOK | wxICON_WARNING, this );
        return;
    }

    const auto& m0 = m_schematic.modules[fmIdx];
    const auto& m1 = m_schematic.modules[tmIdx];
    const auto& e0 = m0.entries[feIdx];
    const auto& e1 = m1.entries[teIdx];

    if( m0.id == m1.id && e0.reference == e1.reference )
    {
        wxMessageBox( _( "Cannot connect a connector to itself." ),
                      _( "Add Connection" ), wxOK | wxICON_WARNING, this );
        return;
    }

    size_t nextNum = m_schematic.connections.size() + 1;
    std::string newId;
    while( true )
    {
        newId = "CONN_" + std::to_string( nextNum++ );
        const bool exists = std::any_of( m_schematic.connections.begin(),
                                         m_schematic.connections.end(),
                                         [&]( const MB_CONNECTION& c ) { return c.id == newId; } );
        if( !exists )
            break;
    }

    MB_CONNECTION conn;
    conn.id = newId;
    const std::string customLabel = labelCtrl->GetValue().Trim().Trim( false ).ToStdString();
    conn.label = customLabel.empty() ? ( e0.reference + "_TO_" + e1.reference ) : customLabel;
    switch( typeChoice->GetSelection() )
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
    m_selectedConnId = conn.id;
    m_schematic.connections.push_back( std::move( conn ) );
    RefreshAll();
}

void MB_SCH_FRAME::OnConnectionManager( wxCommandEvent& ) { OpenConnectionManager(); }
void MB_SCH_FRAME::OnImportEco( wxCommandEvent& ) { OpenEcoPreview( ECO_DIRECTION::IMPORT_FROM_CHILD ); }
void MB_SCH_FRAME::OnPushEco( wxCommandEvent& ) { OpenEcoPreview( ECO_DIRECTION::UPDATE_CHILD_BOARD ); }
void MB_SCH_FRAME::OnRunErc( wxCommandEvent& ) { RefreshAll(); }
void MB_SCH_FRAME::OnOpenAssembly3D( wxCommandEvent& ) { OpenAssembly3D(); }
void MB_SCH_FRAME::OnFitView( wxCommandEvent& ) { m_canvas->FitView(); }

} // namespace MULTIBOARD
