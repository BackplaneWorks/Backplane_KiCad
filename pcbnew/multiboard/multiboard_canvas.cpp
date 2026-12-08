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

#include "multiboard_canvas.h"

#include <wx/dcbuffer.h>
#include <wx/graphics.h>
#include <wx/settings.h>

#include <algorithm>
#include <cmath>


namespace
{
// Sheet: A3 landscape, like a KiCad schematic page.
constexpr double SHEET_W = 420.0;
constexpr double SHEET_H = 297.0;

const wxColour BG_COLOUR( 245, 244, 239 );
const wxColour SHEET_BORDER( 132, 0, 0 );
const wxColour BLOCK_FILL( 255, 255, 230 );
const wxColour BLOCK_BORDER( 132, 0, 0 );
const wxColour TEXT_COLOUR( 0, 0, 0 );
const wxColour NAME_COLOUR( 0, 100, 100 );
const wxColour PORT_COLOUR( 132, 0, 0 );
const wxColour DIRECT_COLOUR( 0, 120, 0 );
const wxColour WIRE_COLOUR( 0, 150, 0 );
const wxColour CABLE_COLOUR( 0, 0, 160 );
const wxColour HARNESS_COLOUR( 128, 0, 160 );
const wxColour ERROR_COLOUR( 220, 20, 20 );
const wxColour WARNING_COLOUR( 230, 130, 0 );
const wxColour SELECT_COLOUR( 40, 120, 255 );


wxColour typeColour( MB_CONNECTION_TYPE aType )
{
    switch( aType )
    {
    case MB_CONNECTION_TYPE::DIRECT:  return DIRECT_COLOUR;
    case MB_CONNECTION_TYPE::WIRE:    return WIRE_COLOUR;
    case MB_CONNECTION_TYPE::CABLE:   return CABLE_COLOUR;
    case MB_CONNECTION_TYPE::HARNESS: return HARNESS_COLOUR;
    }

    return WIRE_COLOUR;
}


double distToSegment( double px, double py, double ax, double ay, double bx, double by )
{
    const double dx = bx - ax, dy = by - ay;
    const double len2 = dx * dx + dy * dy;
    double       t = len2 > 0 ? ( ( px - ax ) * dx + ( py - ay ) * dy ) / len2 : 0;
    t = std::clamp( t, 0.0, 1.0 );
    return std::hypot( px - ( ax + t * dx ), py - ( ay + t * dy ) );
}


/// A font whose glyphs are about aPixels tall on screen (point sizes are 3/4 of a pixel at 96 dpi).
wxFont pxFont( int aPixels, bool aBold )
{
    wxFontInfo info( std::max( 1.0, aPixels * 0.75 ) );

    if( aBold )
        info.Bold();

    return wxFont( info );
}


wxString shortFootprint( const std::string& aFootprint )
{
    wxString fp = wxString::FromUTF8( aFootprint );
    return fp.AfterLast( ':' );
}
} // namespace


MB_SCHEMATIC_CANVAS::MB_SCHEMATIC_CANVAS( wxWindow* aParent ) :
        wxPanel( aParent, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                 wxFULL_REPAINT_ON_RESIZE | wxWANTS_CHARS, wxT( "MultiboardSchematicCanvas" ) )
{
    SetBackgroundStyle( wxBG_STYLE_PAINT );
    Bind( wxEVT_PAINT, &MB_SCHEMATIC_CANVAS::onPaint, this );
    Bind( wxEVT_SIZE, &MB_SCHEMATIC_CANVAS::onSize, this );
    Bind( wxEVT_LEFT_DOWN, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_LEFT_UP, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_LEFT_DCLICK, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_MIDDLE_DOWN, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_MIDDLE_UP, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_RIGHT_DOWN, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_RIGHT_UP, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_MOTION, &MB_SCHEMATIC_CANVAS::onMouse, this );
    Bind( wxEVT_MOUSEWHEEL, &MB_SCHEMATIC_CANVAS::onWheel, this );
}


void MB_SCHEMATIC_CANVAS::SetSystem( MB_SYSTEM* aSystem )
{
    m_system = aSystem;
    m_fitPending = true;
    layoutPorts();
    Refresh();
}


void MB_SCHEMATIC_CANVAS::SetErc( const std::vector<MB_ERC_ITEM>& aItems )
{
    m_connSeverity.clear();
    m_moduleSeverity.clear();

    for( const MB_ERC_ITEM& item : aItems )
    {
        auto worst = [&]( std::map<std::string, MB_SEVERITY>& aMap, const std::string& aKey )
        {
            if( aKey.empty() )
                return;

            auto it = aMap.find( aKey );

            if( it == aMap.end() || item.severity == MB_SEVERITY::ERROR )
                aMap[aKey] = item.severity;
        };

        if( !item.connection.empty() )
            worst( m_connSeverity, item.connection );
        else
            worst( m_moduleSeverity, item.module );
    }

    Refresh();
}


void MB_SCHEMATIC_CANVAS::ZoomToFit()
{
    const wxSize size = GetClientSize();

    if( size.x < 10 || size.y < 10 )
        return;

    // Fit the drawn blocks (and the gap the connection labels use), not the whole page, so a
    // small system opens at a readable zoom; an empty sheet shows the page.
    double x0 = 0, y0 = 0, x1 = SHEET_W, y1 = SHEET_H;

    if( m_system && !m_system->modules.empty() )
    {
        x0 = y0 = 1e9;
        x1 = y1 = -1e9;

        for( const MB_MODULE& m : m_system->modules )
        {
            x0 = std::min( x0, m.x_mm );
            y0 = std::min( y0, m.y_mm );
            x1 = std::max( x1, m.x_mm + m.width_mm );
            y1 = std::max( y1, m.y_mm + m.HeightMm() );
        }

        const double margin = 25.0;
        x0 = std::max( 0.0, x0 - margin );
        y0 = std::max( 0.0, y0 - margin );
        x1 = std::min( SHEET_W, x1 + margin );
        y1 = std::min( SHEET_H, y1 + margin );
    }

    m_scale = std::min( ( size.x - 20.0 ) / ( x1 - x0 ), ( size.y - 20.0 ) / ( y1 - y0 ) );
    m_offsetX = ( size.x - ( x1 - x0 ) * m_scale ) / 2.0 - x0 * m_scale;
    m_offsetY = ( size.y - ( y1 - y0 ) * m_scale ) / 2.0 - y0 * m_scale;
    m_fitPending = false;
    Refresh();
}


void MB_SCHEMATIC_CANVAS::SelectConnection( const std::string& aUuid )
{
    m_selConnection = aUuid;
    m_selModule.clear();
    Refresh();
}


void MB_SCHEMATIC_CANVAS::SelectModule( const std::string& aName )
{
    m_selModule = aName;
    m_selConnection.clear();
    Refresh();
}


void MB_SCHEMATIC_CANVAS::layoutPorts()
{
    m_ports.clear();

    if( !m_system )
        return;

    // Each entry gets one row; it sits on the edge facing the module it connects to.
    for( const MB_MODULE& module : m_system->modules )
    {
        const double centre = module.x_mm + module.width_mm / 2.0;

        for( size_t i = 0; i < module.entries.size(); ++i )
        {
            const MB_ENTRY& entry = module.entries[i];
            PORT            port;
            port.module = &module;
            port.entry = &entry;

            for( const MB_CONNECTION& c : m_system->connections )
            {
                std::string other;

                if( c.from_module == module.name && c.from_entry == entry.ref )
                    other = c.to_module;
                else if( c.to_module == module.name && c.to_entry == entry.ref )
                    other = c.from_module;

                if( const MB_MODULE* o = m_system->FindModule( other ) )
                {
                    port.right = o->x_mm + o->width_mm / 2.0 >= centre;
                    port.connected = true;
                    break;
                }
            }

            port.x = port.right ? module.x_mm + module.width_mm : module.x_mm;
            port.y = module.y_mm + 12.0 + 7.62 * i + 3.81;
            m_ports.push_back( port );
        }
    }
}


const MB_SCHEMATIC_CANVAS::PORT* MB_SCHEMATIC_CANVAS::findPort( const std::string& aModule,
                                                                const std::string& aRef ) const
{
    for( const PORT& p : m_ports )
    {
        if( p.module->name == aModule && p.entry->ref == aRef )
            return &p;
    }

    return nullptr;
}


void MB_SCHEMATIC_CANVAS::onSize( wxSizeEvent& aEvent )
{
    if( m_fitPending )
        ZoomToFit();

    aEvent.Skip();
}


void MB_SCHEMATIC_CANVAS::onPaint( wxPaintEvent& )
{
    wxAutoBufferedPaintDC dc( this );
    dc.SetBackground( wxBrush( wxColour( 200, 200, 200 ) ) );
    dc.Clear();

    if( m_fitPending )
        ZoomToFit();

    std::unique_ptr<wxGraphicsContext> gc( wxGraphicsContext::Create( dc ) );

    if( !gc )
        return;

    gc->SetAntialiasMode( wxANTIALIAS_DEFAULT );
    drawSheet( gc.get() );

    if( m_system )
    {
        layoutPorts();

        for( const MB_CONNECTION& c : m_system->connections )
            drawConnection( gc.get(), c );

        for( const MB_MODULE& m : m_system->modules )
            drawModule( gc.get(), m );
    }

    drawLegend( gc.get() );
}


void MB_SCHEMATIC_CANVAS::drawSheet( wxGraphicsContext* aGc )
{
    // Page
    aGc->SetPen( wxPen( SHEET_BORDER, 1 ) );
    aGc->SetBrush( wxBrush( BG_COLOUR ) );
    aGc->DrawRectangle( toScreenX( 0 ), toScreenY( 0 ), SHEET_W * m_scale, SHEET_H * m_scale );

    // Grid dots every 10 mm when zoomed in enough to read them.
    if( m_scale * 10.0 >= 12.0 )
    {
        aGc->SetPen( *wxTRANSPARENT_PEN );
        aGc->SetBrush( wxBrush( wxColour( 200, 196, 186 ) ) );

        for( double x = 10; x < SHEET_W; x += 10 )
        {
            for( double y = 10; y < SHEET_H; y += 10 )
                aGc->DrawRectangle( toScreenX( x ) - 0.75, toScreenY( y ) - 0.75, 1.5, 1.5 );
        }
    }

    // Inner frame and title block, as on a KiCad drawing sheet.
    aGc->SetBrush( *wxTRANSPARENT_BRUSH );
    aGc->SetPen( wxPen( SHEET_BORDER, std::max( 1.0, 0.25 * m_scale ) ) );
    aGc->DrawRectangle( toScreenX( 10 ), toScreenY( 10 ), ( SHEET_W - 20 ) * m_scale,
                        ( SHEET_H - 20 ) * m_scale );

    const double tbX = SHEET_W - 10 - 110, tbY = SHEET_H - 10 - 22;
    aGc->DrawRectangle( toScreenX( tbX ), toScreenY( tbY ), 110 * m_scale, 22 * m_scale );
    aGc->StrokeLine( toScreenX( tbX ), toScreenY( tbY + 11 ), toScreenX( tbX + 110 ),
                     toScreenY( tbY + 11 ) );

    wxFont title = pxFont( std::max( 6, int( 4.0 * m_scale ) ), true );
    wxFont small = pxFont( std::max( 5, int( 2.6 * m_scale ) ), false );
    aGc->SetFont( title, SHEET_BORDER );
    aGc->DrawText( m_system ? wxString::FromUTF8( m_system->name ) : wxString(),
                   toScreenX( tbX + 2 ), toScreenY( tbY + 2.5 ) );
    aGc->SetFont( small, SHEET_BORDER );
    aGc->DrawText( _( "Multi-board system schematic" ), toScreenX( tbX + 2 ),
                   toScreenY( tbY + 13 ) );

    if( m_system )
    {
        aGc->DrawText( wxString::Format( _( "%zu boards, %zu connections" ),
                                         m_system->modules.size(), m_system->connections.size() ),
                       toScreenX( tbX + 62 ), toScreenY( tbY + 13 ) );
    }
}


void MB_SCHEMATIC_CANVAS::drawModule( wxGraphicsContext* aGc, const MB_MODULE& aModule )
{
    const double x = toScreenX( aModule.x_mm ), y = toScreenY( aModule.y_mm );
    const double w = aModule.width_mm * m_scale, h = aModule.HeightMm() * m_scale;
    const bool   selected = m_selModule == aModule.name;

    wxColour border = BLOCK_BORDER;
    auto     sev = m_moduleSeverity.find( aModule.name );

    if( sev != m_moduleSeverity.end() )
        border = sev->second == MB_SEVERITY::ERROR ? ERROR_COLOUR : WARNING_COLOUR;

    // Drop shadow, body, title band
    aGc->SetPen( *wxTRANSPARENT_PEN );
    aGc->SetBrush( wxBrush( wxColour( 0, 0, 0, 28 ) ) );
    aGc->DrawRectangle( x + 0.8 * m_scale, y + 0.8 * m_scale, w, h );

    aGc->SetBrush( wxBrush( BLOCK_FILL ) );
    aGc->SetPen( wxPen( selected ? SELECT_COLOUR : border, std::max( 1.5, 0.5 * m_scale ) ) );
    aGc->DrawRectangle( x, y, w, h );

    aGc->SetBrush( wxBrush( wxColour( 250, 236, 200 ) ) );
    aGc->SetPen( wxPen( selected ? SELECT_COLOUR : border, std::max( 1.0, 0.25 * m_scale ) ) );
    aGc->DrawRectangle( x, y, w, 10.0 * m_scale );

    // PCB glyph in the title band
    aGc->SetPen( wxPen( wxColour( 0, 90, 40 ), std::max( 1.0, 0.2 * m_scale ) ) );
    aGc->SetBrush( wxBrush( wxColour( 30, 130, 70 ) ) );
    aGc->DrawRoundedRectangle( x + 1.5 * m_scale, y + 2.0 * m_scale, 7 * m_scale, 6 * m_scale,
                               0.8 * m_scale );
    aGc->SetBrush( wxBrush( wxColour( 230, 190, 60 ) ) );

    for( int k = 0; k < 3; ++k )
        aGc->DrawEllipse( x + ( 2.6 + 2.0 * k ) * m_scale, y + 4.3 * m_scale, 1.2 * m_scale,
                          1.2 * m_scale );

    wxFont nameFont = pxFont( std::max( 13, int( 3.6 * m_scale ) ), true );
    wxFont projFont = pxFont( std::max( 9, int( 2.2 * m_scale ) ), false );
    wxFont portFont = pxFont( std::max( 11, int( 2.6 * m_scale ) ), true );
    wxFont portSmall = pxFont( std::max( 9, int( 1.9 * m_scale ) ), false );

    aGc->SetFont( nameFont, NAME_COLOUR );
    aGc->DrawText( wxString::FromUTF8( aModule.name ), x + 10 * m_scale, y + 0.6 * m_scale );
    aGc->SetFont( projFont, wxColour( 90, 90, 90 ) );
    aGc->DrawText( wxString::FromUTF8( aModule.project ), x + 10 * m_scale, y + 5.6 * m_scale );

    if( aModule.entries.empty() )
    {
        aGc->SetFont( projFont, wxColour( 140, 140, 140 ) );
        aGc->DrawText( _( "No board entries: run Import Changes" ), x + 3 * m_scale,
                       y + 14 * m_scale );
    }

    for( const PORT& port : m_ports )
    {
        if( port.module != &aModule )
            continue;

        const double py = toScreenY( port.y );
        const double px = toScreenX( port.x );
        const double s = 1.9 * m_scale;   // half height of the port glyph
        const double d = port.right ? 1.0 : -1.0;

        // Sheet-pin style pentagon pointing out of the block
        wxGraphicsPath path = aGc->CreatePath();
        path.MoveToPoint( px, py - s );
        path.AddLineToPoint( px + d * 2.5 * m_scale, py - s );
        path.AddLineToPoint( px + d * 4.0 * m_scale, py );
        path.AddLineToPoint( px + d * 2.5 * m_scale, py + s );
        path.AddLineToPoint( px, py + s );
        path.CloseSubpath();
        // Entries no connection uses are drawn grey, so they do not read as dangling pins.
        const wxColour portColour = port.connected ? PORT_COLOUR : wxColour( 150, 150, 150 );
        aGc->SetPen( wxPen( portColour, std::max( 1.0, 0.25 * m_scale ) ) );
        aGc->SetBrush( wxBrush( port.connected ? wxColour( 255, 220, 200 ) : wxColour( 235, 235, 235 ) ) );
        aGc->FillPath( path );
        aGc->StrokePath( path );

        // Label inside the block: "J2  MEZZANINE" over "PinSocket_2x05 · 10 pins"
        const wxString top = wxString::FromUTF8( port.entry->ref ) + wxT( "  " )
                             + wxString::FromUTF8( port.entry->value );
        wxString bottom = wxString::Format( wxT( "%s · %d pins%s" ),
                                            shortFootprint( port.entry->footprint ),
                                            port.entry->PinCount(),
                                            port.entry->bottom ? wxString( wxT( " · " ) ) + _( "bottom" ) : wxString() );

        if( !port.connected )
            bottom += wxString( wxT( " · " ) ) + _( "not connected" );
        double tw, th, bw, bh;
        aGc->SetFont( portFont, portColour );
        aGc->GetTextExtent( top, &tw, &th );
        aGc->SetFont( portSmall, wxColour( 80, 80, 80 ) );
        aGc->GetTextExtent( bottom, &bw, &bh );

        const double inset = 1.5 * m_scale;
        const double tx = port.right ? px - inset - tw : px + inset;
        const double bx = port.right ? px - inset - bw : px + inset;

        aGc->SetFont( portFont, portColour );
        aGc->DrawText( top, tx, py - th + 0.2 * m_scale );
        aGc->SetFont( portSmall, wxColour( 80, 80, 80 ) );
        aGc->DrawText( bottom, bx, py + 0.4 * m_scale );
    }
}


void MB_SCHEMATIC_CANVAS::drawConnection( wxGraphicsContext* aGc, const MB_CONNECTION& aConn )
{
    const PORT* a = findPort( aConn.from_module, aConn.from_entry );
    const PORT* b = findPort( aConn.to_module, aConn.to_entry );

    if( !a || !b )
        return;

    // Orthogonal route from port tip to port tip.
    const double ax = toScreenX( a->x + ( a->right ? 4.0 : -4.0 ) ), ay = toScreenY( a->y );
    const double bx = toScreenX( b->x + ( b->right ? 4.0 : -4.0 ) ), by = toScreenY( b->y );
    double       mx = ( ax + bx ) / 2.0;

    if( a->right == b->right )
        mx = a->right ? std::max( ax, bx ) + 10 * m_scale : std::min( ax, bx ) - 10 * m_scale;

    wxGraphicsPath path = aGc->CreatePath();
    path.MoveToPoint( ax, ay );
    path.AddLineToPoint( mx, ay );
    path.AddLineToPoint( mx, by );
    path.AddLineToPoint( bx, by );

    wxColour colour = typeColour( aConn.type );
    auto     sev = m_connSeverity.find( aConn.uuid );
    const bool selected = m_selConnection == aConn.uuid;

    if( selected )
    {
        aGc->SetPen( wxPen( wxColour( SELECT_COLOUR.Red(), SELECT_COLOUR.Green(),
                                      SELECT_COLOUR.Blue(), 90 ),
                            std::max( 8.0, 2.6 * m_scale ) ) );
        aGc->StrokePath( path );
    }

    if( sev != m_connSeverity.end() )
    {
        const wxColour c = sev->second == MB_SEVERITY::ERROR ? ERROR_COLOUR : WARNING_COLOUR;
        aGc->SetPen( wxPen( wxColour( c.Red(), c.Green(), c.Blue(), 70 ),
                            std::max( 6.0, 1.8 * m_scale ) ) );
        aGc->StrokePath( path );
    }

    const double unit = std::max( 1.0, 0.25 * m_scale );

    switch( aConn.type )
    {
    case MB_CONNECTION_TYPE::DIRECT:
        aGc->SetPen( wxPen( colour, 3.0 * unit ) );
        aGc->StrokePath( path );
        break;

    case MB_CONNECTION_TYPE::WIRE:
        aGc->SetPen( wxPen( colour, 1.2 * unit ) );
        aGc->StrokePath( path );
        break;

    case MB_CONNECTION_TYPE::CABLE:
    {
        // Ribbon: wide outline with a light core.
        aGc->SetPen( wxPen( colour, 4.0 * unit ) );
        aGc->StrokePath( path );
        aGc->SetPen( wxPen( wxColour( 210, 220, 255 ), 1.6 * unit ) );
        aGc->StrokePath( path );
        break;
    }

    case MB_CONNECTION_TYPE::HARNESS:
    {
        wxPen band( wxColour( colour.Red(), colour.Green(), colour.Blue(), 110 ), 6.0 * unit );
        aGc->SetPen( band );
        aGc->StrokePath( path );
        wxPen centre( colour, 1.2 * unit, wxPENSTYLE_SHORT_DASH );
        aGc->SetPen( centre );
        aGc->StrokePath( path );
        break;
    }
    }

    // End markers: filled dots at both ends.
    aGc->SetPen( *wxTRANSPARENT_PEN );
    aGc->SetBrush( wxBrush( colour ) );
    const double r = std::max( 2.5, 0.9 * m_scale );
    aGc->DrawEllipse( ax - r, ay - r, 2 * r, 2 * r );
    aGc->DrawEllipse( bx - r, by - r, 2 * r, 2 * r );

    // Label on the vertical run (or the middle of a straight run).
    const MB_ENTRY* fromEntry = m_system->FindEntry( aConn.from_module, aConn.from_entry );
    const size_t    pins = aConn.EffectivePins( fromEntry ).size();
    int             swapped = 0;

    for( const MB_PIN_LINK& link : aConn.pins )
        swapped += link.from_pin != link.to_pin;

    wxString label = wxString::FromUTF8( MbConnectionTypeLabel( aConn.type ) );

    if( !aConn.harness.empty() )
        label += wxT( ": " ) + wxString::FromUTF8( aConn.harness );

    wxString detail = wxString::Format( _( "%zu pins" ), pins );

    if( aConn.length_mm > 0 )
        detail += wxString::Format( wxT( " · %.0f mm" ), aConn.length_mm );

    if( swapped )
        detail += wxString::Format( wxString( wxT( " · " ) ) + _( "%d swapped" ), swapped );

    if( sev != m_connSeverity.end() )
        detail += sev->second == MB_SEVERITY::ERROR ? wxString( wxT( " · " ) ) + _( "ERC error" ) : wxString( wxT( " · " ) ) + _( "ERC warning" );

    wxFont f1 = pxFont( std::max( 6, int( 2.5 * m_scale ) ), true );
    wxFont f2 = pxFont( std::max( 5, int( 2.1 * m_scale ) ), false );
    double w1, h1, w2, h2;
    aGc->SetFont( f1, colour );
    aGc->GetTextExtent( label, &w1, &h1 );
    aGc->SetFont( f2, colour );
    aGc->GetTextExtent( detail, &w2, &h2 );

    const double lw = std::max( w1, w2 ) + 2.0 * m_scale;
    const double lh = h1 + h2 + 1.2 * m_scale;
    const double lx = mx - lw / 2.0;
    const double ly = ( ay + by ) / 2.0 - lh / 2.0;

    aGc->SetPen( wxPen( colour, std::max( 1.0, 0.2 * m_scale ) ) );
    aGc->SetBrush( wxBrush( wxColour( 255, 255, 255, 235 ) ) );
    aGc->DrawRoundedRectangle( lx, ly, lw, lh, 1.0 * m_scale );
    aGc->SetFont( f1, colour );
    aGc->DrawText( label, lx + 1.0 * m_scale, ly + 0.5 * m_scale );

    wxColour detailColour = sev == m_connSeverity.end() ? wxColour( 70, 70, 70 )
                            : sev->second == MB_SEVERITY::ERROR ? ERROR_COLOUR : WARNING_COLOUR;
    aGc->SetFont( f2, detailColour );
    aGc->DrawText( detail, lx + 1.0 * m_scale, ly + 0.6 * m_scale + h1 );
}


void MB_SCHEMATIC_CANVAS::drawLegend( wxGraphicsContext* aGc )
{
    // Screen-space legend in the lower-left corner.
    const double x = 12, w = 178, rowH = 18;
    const double h = rowH * 6 + 10;
    const double y = GetClientSize().y - h - 12;

    aGc->SetPen( wxPen( wxColour( 160, 160, 160 ) ) );
    aGc->SetBrush( wxBrush( wxColour( 255, 255, 255, 235 ) ) );
    aGc->DrawRoundedRectangle( x, y, w, h, 4 );

    wxFont font( wxFontInfo( 9 ) );
    wxFont bold( wxFontInfo( 9 ).Bold() );
    aGc->SetFont( bold, wxColour( 40, 40, 40 ) );
    aGc->DrawText( _( "Connection types" ), x + 8, y + 5 );

    int row = 1;

    for( MB_CONNECTION_TYPE t : { MB_CONNECTION_TYPE::DIRECT, MB_CONNECTION_TYPE::WIRE,
                                  MB_CONNECTION_TYPE::CABLE, MB_CONNECTION_TYPE::HARNESS } )
    {
        const double ly = y + 5 + rowH * row + 7;
        const wxColour c = typeColour( t );
        wxGraphicsPath p = aGc->CreatePath();
        p.MoveToPoint( x + 10, ly );
        p.AddLineToPoint( x + 50, ly );

        switch( t )
        {
        case MB_CONNECTION_TYPE::DIRECT:
            aGc->SetPen( wxPen( c, 3 ) );
            aGc->StrokePath( p );
            break;
        case MB_CONNECTION_TYPE::WIRE:
            aGc->SetPen( wxPen( c, 1.2 ) );
            aGc->StrokePath( p );
            break;
        case MB_CONNECTION_TYPE::CABLE:
            aGc->SetPen( wxPen( c, 4 ) );
            aGc->StrokePath( p );
            aGc->SetPen( wxPen( wxColour( 210, 220, 255 ), 1.6 ) );
            aGc->StrokePath( p );
            break;
        case MB_CONNECTION_TYPE::HARNESS:
            aGc->SetPen( wxPen( wxColour( c.Red(), c.Green(), c.Blue(), 110 ), 6 ) );
            aGc->StrokePath( p );
            aGc->SetPen( wxPen( c, 1.2, wxPENSTYLE_SHORT_DASH ) );
            aGc->StrokePath( p );
            break;
        }

        aGc->SetFont( font, wxColour( 40, 40, 40 ) );
        aGc->DrawText( wxString::FromUTF8( MbConnectionTypeLabel( t ) ), x + 60, ly - 7 );
        row++;
    }

    const double ly = y + 5 + rowH * row + 7;
    aGc->SetPen( wxPen( wxColour( 220, 20, 20, 90 ), 6 ) );
    aGc->StrokeLine( x + 10, ly, x + 28, ly );
    aGc->SetPen( wxPen( wxColour( 230, 130, 0, 90 ), 6 ) );
    aGc->StrokeLine( x + 32, ly, x + 50, ly );
    aGc->SetFont( font, wxColour( 40, 40, 40 ) );
    aGc->DrawText( _( "ERC error / warning" ), x + 60, ly - 7 );
}


std::string MB_SCHEMATIC_CANVAS::hitConnection( double aX, double aY ) const
{
    if( !m_system )
        return {};

    for( const MB_CONNECTION& c : m_system->connections )
    {
        const PORT* a = findPort( c.from_module, c.from_entry );
        const PORT* b = findPort( c.to_module, c.to_entry );

        if( !a || !b )
            continue;

        const double ax = toScreenX( a->x + ( a->right ? 4.0 : -4.0 ) ), ay = toScreenY( a->y );
        const double bx = toScreenX( b->x + ( b->right ? 4.0 : -4.0 ) ), by = toScreenY( b->y );
        double       mx = ( ax + bx ) / 2.0;

        if( a->right == b->right )
            mx = a->right ? std::max( ax, bx ) + 10 * m_scale : std::min( ax, bx ) - 10 * m_scale;

        const double d = std::min( { distToSegment( aX, aY, ax, ay, mx, ay ),
                                     distToSegment( aX, aY, mx, ay, mx, by ),
                                     distToSegment( aX, aY, mx, by, bx, by ) } );

        if( d < std::max( 5.0, 1.5 * m_scale ) )
            return c.uuid;
    }

    return {};
}


std::string MB_SCHEMATIC_CANVAS::hitModule( double aX, double aY ) const
{
    if( !m_system )
        return {};

    const double sx = toSheetX( aX ), sy = toSheetY( aY );

    for( auto it = m_system->modules.rbegin(); it != m_system->modules.rend(); ++it )
    {
        if( sx >= it->x_mm && sx <= it->x_mm + it->width_mm && sy >= it->y_mm
            && sy <= it->y_mm + it->HeightMm() )
        {
            return it->name;
        }
    }

    return {};
}


void MB_SCHEMATIC_CANVAS::onMouse( wxMouseEvent& aEvent )
{
    const wxPoint pos = aEvent.GetPosition();

    if( aEvent.LeftDown() )
    {
        SetFocus();
        const std::string module = hitModule( pos.x, pos.y );
        const std::string conn = module.empty() ? hitConnection( pos.x, pos.y ) : std::string();
        m_selModule = module;
        m_selConnection = conn;
        m_dragging = !module.empty();
        m_lastMouse = pos;
        CaptureMouse();
        Refresh();

        if( OnSelectionChanged )
            OnSelectionChanged();
    }
    else if( aEvent.LeftUp() )
    {
        if( HasCapture() )
            ReleaseMouse();

        if( m_dragging && OnModified && m_system )
        {
            // Snap the block to the 1.27 mm schematic grid.
            if( MB_MODULE* m = m_system->FindModule( m_selModule ) )
            {
                m->x_mm = std::round( m->x_mm / 1.27 ) * 1.27;
                m->y_mm = std::round( m->y_mm / 1.27 ) * 1.27;
            }

            OnModified();
        }

        m_dragging = false;
        Refresh();
    }
    else if( aEvent.LeftDClick() )
    {
        const std::string conn = hitConnection( pos.x, pos.y );

        if( !conn.empty() && OnOpenConnection )
            OnOpenConnection( conn );
    }
    else if( aEvent.MiddleDown() || aEvent.RightDown() )
    {
        m_panning = true;
        m_lastMouse = pos;
    }
    else if( aEvent.MiddleUp() || aEvent.RightUp() )
    {
        m_panning = false;
    }
    else if( aEvent.Dragging() )
    {
        const double dx = pos.x - m_lastMouse.x, dy = pos.y - m_lastMouse.y;
        m_lastMouse = pos;

        if( m_dragging && m_system )
        {
            if( MB_MODULE* m = m_system->FindModule( m_selModule ) )
            {
                m->x_mm += dx / m_scale;
                m->y_mm += dy / m_scale;
            }

            Refresh();
        }
        else if( m_panning )
        {
            m_offsetX += dx;
            m_offsetY += dy;
            Refresh();
        }
    }
    else if( aEvent.Moving() )
    {
        const bool overSomething = !hitModule( pos.x, pos.y ).empty()
                                   || !hitConnection( pos.x, pos.y ).empty();
        SetCursor( overSomething ? wxCursor( wxCURSOR_HAND ) : wxNullCursor );
    }
}


void MB_SCHEMATIC_CANVAS::onWheel( wxMouseEvent& aEvent )
{
    const double factor = aEvent.GetWheelRotation() > 0 ? 1.15 : 1.0 / 1.15;
    const wxPoint pos = aEvent.GetPosition();
    const double  sx = toSheetX( pos.x ), sy = toSheetY( pos.y );

    m_scale = std::clamp( m_scale * factor, 0.5, 40.0 );
    m_offsetX = pos.x - sx * m_scale;
    m_offsetY = pos.y - sy * m_scale;
    Refresh();
}
