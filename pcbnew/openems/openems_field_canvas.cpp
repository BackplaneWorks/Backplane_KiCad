/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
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

#include "openems_field_canvas.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>

#include <algorithm>
#include <cmath>
#include <iomanip>
#include <sstream>

namespace OPENEMS
{

OPENEMS_FIELD_CANVAS::OPENEMS_FIELD_CANVAS( wxWindow* aParent ) :
        wxPanel( aParent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE )
{
    SetBackgroundStyle( wxBG_STYLE_PAINT );
    Bind( wxEVT_PAINT, &OPENEMS_FIELD_CANVAS::onPaint, this );
    Bind( wxEVT_SIZE, &OPENEMS_FIELD_CANVAS::onSize, this );
}


void OPENEMS_FIELD_CANVAS::SetModel( const BOARD_EM_MODEL& aModel )
{
    m_model    = aModel;
    m_hasModel = true;
    Refresh();
}


void OPENEMS_FIELD_CANVAS::SetFieldData( int aNx, int aNy, const std::vector<float>& aFieldSliceXY,
                                         double aSliceZMm )
{
    m_fieldNx      = aNx;
    m_fieldNy      = aNy;
    m_fieldSliceXY = aFieldSliceXY;
    m_sliceZMm     = aSliceZMm;
    Refresh();
}


void OPENEMS_FIELD_CANVAS::ClearFieldData()
{
    m_fieldNx = 0;
    m_fieldNy = 0;
    m_fieldSliceXY.clear();
    Refresh();
}


void OPENEMS_FIELD_CANVAS::SetShowMesh( bool aShow )   { m_showMesh = aShow; Refresh(); }
void OPENEMS_FIELD_CANVAS::SetShowCopper( bool aShow ) { m_showCopper = aShow; Refresh(); }
void OPENEMS_FIELD_CANVAS::SetShowField( bool aShow )  { m_showField = aShow; Refresh(); }
void OPENEMS_FIELD_CANVAS::SetShowPorts( bool aShow )  { m_showPorts = aShow; Refresh(); }
void OPENEMS_FIELD_CANVAS::SetLogScale( bool aLog )    { m_logScale = aLog; Refresh(); }


void OPENEMS_FIELD_CANVAS::onSize( wxSizeEvent& aEvent )
{
    Refresh();
    aEvent.Skip();
}


wxColour OPENEMS_FIELD_CANVAS::mapFieldColour( double aNorm )
{
    // Smooth perceptual Inferno-inspired heatmap: deep indigo -> magenta -> orange -> bright yellow
    double t = std::clamp( aNorm, 0.0, 1.0 );

    struct Stop { double t; unsigned char r, g, b; };
    static const Stop stops[] = {
        { 0.00,  16,  18,  42 },
        { 0.25,  72,  24, 118 },
        { 0.50, 168,  42, 100 },
        { 0.75, 238, 118,  34 },
        { 1.00, 252, 244, 152 }
    };

    for( int i = 0; i < 4; ++i )
    {
        if( t <= stops[i + 1].t )
        {
            double u = ( t - stops[i].t ) / ( stops[i + 1].t - stops[i].t );
            auto   lerp = [&]( unsigned char a, unsigned char b ) -> unsigned char
            {
                return static_cast<unsigned char>( std::clamp( a + u * ( b - a ), 0.0, 255.0 ) );
            };
            return wxColour( lerp( stops[i].r, stops[i + 1].r ),
                             lerp( stops[i].g, stops[i + 1].g ),
                             lerp( stops[i].b, stops[i + 1].b ) );
        }
    }

    return wxColour( 252, 244, 152 );
}


void OPENEMS_FIELD_CANVAS::onPaint( wxPaintEvent& )
{
    wxAutoBufferedPaintDC dc( this );
    const wxSize          sz = GetClientSize();

    dc.SetBackground( wxBrush( wxColour( 22, 27, 34 ) ) );
    dc.Clear();

    if( sz.x < 40 || sz.y < 40 )
        return;

    if( !m_hasModel || m_model.mesh.xLinesMm.size() < 2 || m_model.mesh.yLinesMm.size() < 2 )
    {
        dc.SetTextForeground( wxColour( 160, 170, 185 ) );
        dc.DrawText( _( "Run a simulation or click Sync PCB Selection to preview mesh & E-field." ), 20, 20 );
        return;
    }

    const int marginLeft   = 56;
    const int marginRight  = 92;
    const int marginTop    = 36;
    const int marginBottom = 42;

    const int plotW = std::max( 20, sz.x - marginLeft - marginRight );
    const int plotH = std::max( 20, sz.y - marginTop - marginBottom );

    const auto& xLines = m_model.mesh.xLinesMm;
    const auto& yLines = m_model.mesh.yLinesMm;

    double domMinX = xLines.front();
    double domMaxX = xLines.back();
    double domMinY = yLines.front();
    double domMaxY = yLines.back();

    double spanX = std::max( 0.1, domMaxX - domMinX );
    double spanY = std::max( 0.1, domMaxY - domMinY );

    // Preserve aspect ratio inside plot viewport
    double scale   = std::min( plotW / spanX, plotH / spanY );
    double drawW   = spanX * scale;
    double drawH   = spanY * scale;
    double originX = marginLeft + 0.5 * ( plotW - drawW );
    double originY = marginTop + 0.5 * ( plotH - drawH );

    auto toScreenX = [&]( double xMm ) -> int
    {
        return static_cast<int>( std::round( originX + ( xMm - domMinX ) * scale ) );
    };

    auto toScreenY = [&]( double yMm ) -> int
    {
        return static_cast<int>( std::round( originY + drawH - ( yMm - domMinY ) * scale ) );
    };

    // 1. Draw E-field heatmap if present
    bool hasField = m_showField && m_fieldNx == static_cast<int>( xLines.size() )
                    && m_fieldNy == static_cast<int>( yLines.size() )
                    && m_fieldSliceXY.size() == static_cast<size_t>( m_fieldNx ) * m_fieldNy;

    float maxE = 0.0f;
    if( hasField )
    {
        for( float v : m_fieldSliceXY )
            maxE = std::max( maxE, v );
    }

    if( hasField && maxE > 1e-12f )
    {
        dc.SetPen( *wxTRANSPARENT_PEN );
        const double minDb = -40.0;

        for( int j = 0; j < m_fieldNy - 1; ++j )
        {
            int sy0 = toScreenY( yLines[j + 1] );
            int sy1 = toScreenY( yLines[j] );
            int rh  = std::max( 1, sy1 - sy0 + 1 );

            for( int i = 0; i < m_fieldNx - 1; ++i )
            {
                float val  = m_fieldSliceXY[static_cast<size_t>( j ) * m_fieldNx + i];
                double rel = std::max( 1e-6, static_cast<double>( val / maxE ) );
                double norm = m_logScale ? std::clamp( ( 20.0 * std::log10( rel ) - minDb ) / ( -minDb ), 0.0, 1.0 )
                                         : std::clamp( rel, 0.0, 1.0 );

                int sx0 = toScreenX( xLines[i] );
                int sx1 = toScreenX( xLines[i + 1] );
                int rw  = std::max( 1, sx1 - sx0 + 1 );

                dc.SetBrush( wxBrush( mapFieldColour( norm ) ) );
                dc.DrawRectangle( sx0, sy0, rw, rh );
            }
        }
    }
    else
    {
        // Draw substrate board footprint box
        dc.SetBrush( wxBrush( wxColour( 26, 48, 38 ) ) );
        dc.SetPen( wxPen( wxColour( 66, 140, 96 ), 1 ) );
        int bx0 = toScreenX( m_model.xMinMm );
        int bx1 = toScreenX( m_model.xMaxMm );
        int by0 = toScreenY( m_model.yMaxMm );
        int by1 = toScreenY( m_model.yMinMm );
        dc.DrawRectangle( bx0, by0, std::max( 2, bx1 - bx0 ), std::max( 2, by1 - by0 ) );
    }

    // 2. Draw graded Yee FDTD mesh overlay
    if( m_showMesh )
    {
        dc.SetPen( wxPen( wxColour( 110, 145, 185 ), 1, wxPENSTYLE_DOT ) );
        int topY = toScreenY( domMaxY );
        int botY = toScreenY( domMinY );
        int lftX = toScreenX( domMinX );
        int rgtX = toScreenX( domMaxX );

        for( double x : xLines )
        {
            int sx = toScreenX( x );
            dc.DrawLine( sx, topY, sx, botY );
        }

        for( double y : yLines )
        {
            int sy = toScreenY( y );
            dc.DrawLine( lftX, sy, rgtX, sy );
        }
    }

    // 3. Draw board substrate outline
    dc.SetBrush( *wxTRANSPARENT_BRUSH );
    dc.SetPen( wxPen( wxColour( 120, 210, 150 ), 1, wxPENSTYLE_LONG_DASH ) );
    {
        int bx0 = toScreenX( m_model.xMinMm );
        int bx1 = toScreenX( m_model.xMaxMm );
        int by0 = toScreenY( m_model.yMaxMm );
        int by1 = toScreenY( m_model.yMinMm );
        dc.DrawRectangle( bx0, by0, std::max( 2, bx1 - bx0 ), std::max( 2, by1 - by0 ) );
    }

    // 4. Draw extracted PCB copper geometry
    if( m_showCopper )
    {
        // Copper zones (outlines)
        dc.SetBrush( *wxTRANSPARENT_BRUSH );
        for( const COPPER_POLY& poly : m_model.polygons )
        {
            if( poly.verticesMm.size() < 3 )
                continue;

            wxColour col = ( poly.layer == F_Cu ) ? wxColour( 235, 110, 95 ) : wxColour( 90, 170, 240 );
            dc.SetPen( wxPen( col, 1 ) );
            std::vector<wxPoint> pts;
            pts.reserve( poly.verticesMm.size() );
            for( const auto& [vx, vy] : poly.verticesMm )
                pts.emplace_back( toScreenX( vx ), toScreenY( vy ) );
            dc.DrawPolygon( static_cast<int>( pts.size() ), pts.data() );
        }

        // Copper tracks
        for( const COPPER_SEGMENT& seg : m_model.segments )
        {
            int penW = std::max( 2, static_cast<int>( std::round( seg.widthMm * scale ) ) );
            wxColour col = ( seg.layer == F_Cu ) ? wxColour( 245, 192, 92 ) : wxColour( 110, 185, 250 );
            wxPen pen( col, penW );
            pen.SetCap( wxCAP_ROUND );
            dc.SetPen( pen );
            dc.DrawLine( toScreenX( seg.x0Mm ), toScreenY( seg.y0Mm ),
                         toScreenX( seg.x1Mm ), toScreenY( seg.y1Mm ) );
        }

        // Pads
        for( const COPPER_PAD& pad : m_model.pads )
        {
            wxColour col = ( pad.layer == F_Cu ) ? wxColour( 250, 210, 115 ) : wxColour( 120, 195, 255 );
            dc.SetPen( wxPen( col, 1 ) );
            dc.SetBrush( wxBrush( col ) );
            int cx = toScreenX( pad.xMm );
            int cy = toScreenY( pad.yMm );
            int rx = std::max( 2, static_cast<int>( std::round( 0.5 * pad.sizeXMm * scale ) ) );
            int ry = std::max( 2, static_cast<int>( std::round( 0.5 * pad.sizeYMm * scale ) ) );
            if( pad.isRound )
                dc.DrawCircle( cx, cy, std::max( rx, ry ) );
            else
                dc.DrawRectangle( cx - rx, cy - ry, 2 * rx, 2 * ry );
        }

        // Vias
        for( const COPPER_VIA& v : m_model.vias )
        {
            int cx = toScreenX( v.xMm );
            int cy = toScreenY( v.yMm );
            int r  = std::max( 3, static_cast<int>( std::round( 0.5 * v.diameterMm * scale ) ) );
            dc.SetPen( wxPen( wxColour( 235, 235, 240 ), 2 ) );
            dc.SetBrush( wxBrush( wxColour( 40, 44, 52 ) ) );
            dc.DrawCircle( cx, cy, r );
        }
    }

    // 5. Draw port markers
    if( m_showPorts )
    {
        wxFont portFont( 8, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        dc.SetFont( portFont );

        for( const PORT_CONFIG& p : m_model.ports )
        {
            int cx = toScreenX( p.xMm );
            int cy = toScreenY( p.yMm );
            int rx = std::max( 5, static_cast<int>( std::round( 0.5 * p.widthMm * scale ) ) );
            int ry = std::max( 5, static_cast<int>( std::round( 0.5 * p.lengthMm * scale ) ) );

            wxColour pCol = p.active ? wxColour( 64, 240, 150 ) : wxColour( 96, 195, 255 );
            dc.SetPen( wxPen( pCol, 2 ) );
            dc.SetBrush( *wxTRANSPARENT_BRUSH );
            dc.DrawRectangle( cx - rx, cy - ry, 2 * rx, 2 * ry );

            wxString tag = wxString::Format( "P%d%s (%.0f\u03A9)", p.id, p.active ? " [TX]" : "",
                                             p.impedanceOhm );
            wxSize   ts  = dc.GetTextExtent( tag );
            int      lx  = std::clamp( cx + rx + 4, 4, sz.x - ts.x - 10 );
            int      ly  = std::clamp( cy - ts.y / 2, 4, sz.y - ts.y - 4 );
            dc.SetPen( wxPen( pCol, 1 ) );
            dc.SetBrush( wxBrush( wxColour( 20, 26, 36 ) ) );
            dc.DrawRectangle( lx - 3, ly - 2, ts.x + 6, ts.y + 4 );
            dc.SetTextForeground( pCol );
            dc.DrawText( tag, lx, ly );
        }
    }

    // 6. Title header & colorbar
    wxFont titleFont( 9, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
    dc.SetFont( titleFont );
    dc.SetTextForeground( wxColour( 225, 232, 240 ) );

    wxString header = wxString::Format(
            _( "Mesh: %d x %d x %d (%zu cells)  |  Domain: %.1f x %.1f mm%s" ),
            m_model.mesh.Nx(), m_model.mesh.Ny(), m_model.mesh.Nz(), m_model.mesh.TotalCells(),
            spanX, spanY,
            ( hasField && maxE > 1e-12f )
                    ? wxString::Format( _( "  |  |E(x,y)| @ z=%.2f mm (Peak %.1f V/m)" ), m_sliceZMm, maxE )
                    : wxString() );
    dc.DrawText( header, marginLeft, 10 );

    // Coordinate axes border & min/max labels
    dc.SetPen( wxPen( wxColour( 120, 130, 145 ), 1 ) );
    dc.SetBrush( *wxTRANSPARENT_BRUSH );
    dc.DrawRectangle( static_cast<int>( originX ), static_cast<int>( originY ),
                      static_cast<int>( drawW ), static_cast<int>( drawH ) );

    wxFont axisFont( 8, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL );
    dc.SetFont( axisFont );
    dc.SetTextForeground( wxColour( 180, 190, 205 ) );
    dc.DrawText( wxString::Format( "%.1f mm", domMinX ), static_cast<int>( originX ),
                 static_cast<int>( originY + drawH + 6 ) );
    dc.DrawText( wxString::Format( "%.1f mm", domMaxX ), static_cast<int>( originX + drawW - 46 ),
                 static_cast<int>( originY + drawH + 6 ) );
    dc.DrawText( wxString::Format( "%.1f", domMaxY ), 6, static_cast<int>( originY ) );
    dc.DrawText( wxString::Format( "%.1f", domMinY ), 6, static_cast<int>( originY + drawH - 12 ) );

    // Draw colorbar when field heatmap is active
    if( hasField && maxE > 1e-12f )
    {
        int cbX = sz.x - marginRight + 16;
        int cbY = marginTop;
        int cbW = 16;
        int cbH = std::max( 40, plotH );

        dc.SetPen( *wxTRANSPARENT_PEN );
        for( int dy = 0; dy < cbH; ++dy )
        {
            double norm = 1.0 - static_cast<double>( dy ) / static_cast<double>( cbH );
            dc.SetBrush( wxBrush( mapFieldColour( norm ) ) );
            dc.DrawRectangle( cbX, cbY + dy, cbW, 1 );
        }

        dc.SetPen( wxPen( wxColour( 160, 170, 185 ), 1 ) );
        dc.SetBrush( *wxTRANSPARENT_BRUSH );
        dc.DrawRectangle( cbX, cbY, cbW, cbH );

        dc.SetTextForeground( wxColour( 200, 210, 225 ) );
        dc.DrawText( m_logScale ? "0 dB" : "100%", cbX + cbW + 6, cbY - 2 );
        dc.DrawText( m_logScale ? "-20 dB" : "50%", cbX + cbW + 6, cbY + cbH / 2 - 6 );
        dc.DrawText( m_logScale ? "-40 dB" : "0%", cbX + cbW + 6, cbY + cbH - 12 );
    }
}

} // namespace OPENEMS
