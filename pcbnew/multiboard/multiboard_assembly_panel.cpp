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

#include "multiboard_assembly_panel.h"
#include "multiboard_reports.h"

#include <reporter.h>

#include <wx/busyinfo.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/dcbuffer.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/scrolwin.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/utils.h>

#include <cmath>


// ---------------------------------------------------------------------------------------------
// MB_3D_VIEW
// ---------------------------------------------------------------------------------------------

MB_3D_VIEW::MB_3D_VIEW( wxWindow* aParent ) :
        wxPanel( aParent, wxID_ANY, wxDefaultPosition, wxSize( 640, 480 ),
                 wxFULL_REPAINT_ON_RESIZE, wxT( "MultiboardAssemblyView" ) )
{
    SetBackgroundStyle( wxBG_STYLE_PAINT );
    Bind( wxEVT_PAINT, &MB_3D_VIEW::onPaint, this );
    Bind( wxEVT_SIZE, [this]( wxSizeEvent& e ) { m_dirty = true; Refresh(); e.Skip(); } );
    Bind( wxEVT_LEFT_DOWN, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_LEFT_UP, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_RIGHT_DOWN, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_RIGHT_UP, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_MIDDLE_DOWN, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_MIDDLE_UP, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_MOTION, &MB_3D_VIEW::onMouse, this );
    Bind( wxEVT_MOUSEWHEEL, &MB_3D_VIEW::onWheel, this );
    Bind( wxEVT_IDLE, &MB_3D_VIEW::onIdle, this );
}


void MB_3D_VIEW::SetScene( std::vector<MB_RENDER_ITEM> aItems,
                           std::vector<MB_RENDER_OVERLAY> aOverlays,
                           std::vector<std::pair<wxString, std::array<double, 3>>> aLabels )
{
    const bool first = m_items.empty();
    m_items = std::move( aItems );
    m_overlays = std::move( aOverlays );
    m_labels = std::move( aLabels );

    if( first )
        Fit();

    m_dirty = true;
    Refresh();
}


void MB_3D_VIEW::Fit()
{
    std::array<double, 3> lo, hi;

    if( MbItemsBounds( m_items, lo, hi ) )
        m_camera.Fit( lo, hi );

    m_dirty = true;
    Refresh();
}


void MB_3D_VIEW::SetView( double aYaw, double aPitch )
{
    m_camera.yaw_deg = aYaw;
    m_camera.pitch_deg = aPitch;
    Fit();
}


void MB_3D_VIEW::render( int aSupersample )
{
    const wxSize size = GetClientSize();

    if( size.x < 4 || size.y < 4 )
        return;

    std::vector<uint8_t> rgb = m_renderer.Render( size.x, size.y, m_items, m_overlays, m_camera,
                                                  aSupersample );
    wxImage image( size.x, size.y, false );
    std::copy( rgb.begin(), rgb.end(), image.GetData() );
    m_bitmap = wxBitmap( image );
    m_dirty = false;
}


void MB_3D_VIEW::onIdle( wxIdleEvent& aEvent )
{
    // After an interactive move, redraw once more with anti-aliasing.
    if( m_needsHiQuality && !m_orbiting && !m_panning )
    {
        m_needsHiQuality = false;
        m_dirty = true;
        Refresh();
    }

    aEvent.Skip();
}


void MB_3D_VIEW::onPaint( wxPaintEvent& )
{
    wxAutoBufferedPaintDC dc( this );
    const bool            interactive = m_orbiting || m_panning;

    if( m_dirty || !m_bitmap.IsOk() || m_bitmap.GetSize() != GetClientSize() )
        render( interactive ? 1 : 2 );

    if( m_bitmap.IsOk() )
        dc.DrawBitmap( m_bitmap, 0, 0 );

    std::unique_ptr<wxGraphicsContext> gc( wxGraphicsContext::Create( dc ) );

    if( !gc )
        return;

    const wxSize size = GetClientSize();

    // Board / collision labels
    wxFont font( wxFontInfo( 10 ).Bold() );

    for( const auto& [text, pos] : m_labels )
    {
        auto p = MB_RENDERER::Project( pos, m_camera, size.x, size.y );

        if( !p )
            continue;

        const bool collision = text.StartsWith( wxT( "⚠" ) );
        gc->SetFont( font, collision ? wxColour( 255, 255, 255 ) : wxColour( 20, 20, 20 ) );
        double w, h;
        gc->GetTextExtent( text, &w, &h );
        const double x = ( *p )[0] - w / 2, y = ( *p )[1] - h - 6;
        gc->SetPen( wxPen( collision ? wxColour( 160, 0, 0 ) : wxColour( 90, 90, 90 ) ) );
        gc->SetBrush( wxBrush( collision ? wxColour( 210, 30, 30, 230 )
                                         : wxColour( 255, 255, 255, 215 ) ) );
        gc->DrawRoundedRectangle( x - 5, y - 2, w + 10, h + 4, 4 );
        gc->DrawText( text, x, y );
        gc->StrokeLine( ( *p )[0], y + h + 2, ( *p )[0], ( *p )[1] );
    }

    // Axis gizmo, lower left
    const double cx = 46, cy = size.y - 46, len = 30;
    const double yaw = m_camera.yaw_deg * M_PI / 180, pitch = m_camera.pitch_deg * M_PI / 180;
    const std::array<double, 3> dir{ std::cos( pitch ) * std::cos( yaw ),
                                     std::cos( pitch ) * std::sin( yaw ), std::sin( pitch ) };
    std::array<double, 3> right{ dir[1], -dir[0], 0 };
    const double rl = std::hypot( right[0], right[1] );
    right = { right[0] / rl, right[1] / rl, 0 };
    // up = right x (-dir)
    const std::array<double, 3> f{ -dir[0], -dir[1], -dir[2] };
    const std::array<double, 3> up{ right[1] * f[2] - right[2] * f[1],
                                    right[2] * f[0] - right[0] * f[2],
                                    right[0] * f[1] - right[1] * f[0] };
    const std::pair<wxString, wxColour> axes[3] = { { wxT( "X" ), wxColour( 220, 40, 40 ) },
                                                    { wxT( "Y" ), wxColour( 40, 170, 40 ) },
                                                    { wxT( "Z" ), wxColour( 40, 80, 230 ) } };

    for( int k = 0; k < 3; ++k )
    {
        std::array<double, 3> a{ 0, 0, 0 };
        a[k] = 1;
        const double sx = a[0] * right[0] + a[1] * right[1] + a[2] * right[2];
        const double sy = a[0] * up[0] + a[1] * up[1] + a[2] * up[2];
        gc->SetPen( wxPen( axes[k].second, 2.5 ) );
        gc->StrokeLine( cx, cy, cx + sx * len, cy - sy * len );
        gc->SetFont( wxFont( wxFontInfo( 9 ).Bold() ), axes[k].second );
        gc->DrawText( axes[k].first, cx + sx * ( len + 6 ) - 4, cy - sy * ( len + 6 ) - 7 );
    }

    gc->SetFont( wxFont( wxFontInfo( 9 ) ), wxColour( 40, 40, 40 ) );
    gc->DrawText( _( "Left drag: orbit | Right drag: pan | Wheel: zoom" ), 10, 8 );
}


void MB_3D_VIEW::onMouse( wxMouseEvent& aEvent )
{
    const wxPoint pos = aEvent.GetPosition();

    if( aEvent.LeftDown() )
    {
        m_orbiting = true;
        m_last = pos;
        CaptureMouse();
    }
    else if( aEvent.RightDown() || aEvent.MiddleDown() )
    {
        m_panning = true;
        m_last = pos;
        CaptureMouse();
    }
    else if( aEvent.LeftUp() || aEvent.RightUp() || aEvent.MiddleUp() )
    {
        m_orbiting = m_panning = false;

        if( HasCapture() )
            ReleaseMouse();

        m_needsHiQuality = true;
    }
    else if( aEvent.Dragging() && ( m_orbiting || m_panning ) )
    {
        const double dx = pos.x - m_last.x, dy = pos.y - m_last.y;
        m_last = pos;

        if( m_orbiting )
        {
            m_camera.yaw_deg -= dx * 0.4;
            m_camera.pitch_deg = std::clamp( m_camera.pitch_deg + dy * 0.4, -89.0, 89.0 );
        }
        else
        {
            const double scale = m_camera.distance * std::tan( m_camera.fov_deg * M_PI / 360 ) * 2
                                 / std::max( 1, GetClientSize().y );
            const double yaw = m_camera.yaw_deg * M_PI / 180;
            const double pitch = m_camera.pitch_deg * M_PI / 180;
            const double f[3] = { -std::cos( pitch ) * std::cos( yaw ),
                                  -std::cos( pitch ) * std::sin( yaw ), -std::sin( pitch ) };
            double       r[3] = { f[1], -f[0], 0.0 };
            const double rl = std::max( 1e-9, std::hypot( r[0], r[1] ) );
            r[0] /= rl;
            r[1] /= rl;
            const double u[3] = { r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2],
                                  r[0] * f[1] - r[1] * f[0] };

            for( int k = 0; k < 3; ++k )
                m_camera.target[k] += -r[k] * dx * scale + u[k] * dy * scale;
        }

        m_dirty = true;
        Refresh();
    }
}


void MB_3D_VIEW::onWheel( wxMouseEvent& aEvent )
{
    m_camera.distance *= aEvent.GetWheelRotation() > 0 ? 1.0 / 1.15 : 1.15;
    m_dirty = true;
    m_needsHiQuality = true;
    Refresh();
}


// ---------------------------------------------------------------------------------------------
// MB_ASSEMBLY_PANEL
// ---------------------------------------------------------------------------------------------

namespace
{
wxSpinCtrlDouble* spin( wxWindow* aParent, double aMin, double aMax, double aStep )
{
    auto* s = new wxSpinCtrlDouble( aParent, wxID_ANY, wxEmptyString, wxDefaultPosition,
                                    wxSize( 96, -1 ), wxSP_ARROW_KEYS, aMin, aMax, 0, aStep );
    s->SetDigits( 2 );
    return s;
}
} // namespace


MB_ASSEMBLY_PANEL::MB_ASSEMBLY_PANEL( wxWindow* aParent ) :
        wxPanel( aParent, wxID_ANY )
{
    auto* main = new wxBoxSizer( wxHORIZONTAL );

    m_view = new MB_3D_VIEW( this );
    main->Add( m_view, 1, wxEXPAND );

    auto* side = new wxScrolledWindow( this, wxID_ANY, wxDefaultPosition, wxSize( 380, -1 ) );
    side->SetScrollRate( 0, 10 );
    auto* col = new wxBoxSizer( wxVERTICAL );

    // View buttons
    auto* viewBox = new wxStaticBoxSizer( wxHORIZONTAL, side, _( "View" ) );
    const std::tuple<wxString, double, double> views[] = { { _( "Iso" ), -50, 28 },
                                                           { _( "Top" ), -90, 89 },
                                                           { _( "Front" ), -90, 0 },
                                                           { _( "Right" ), 0, 0 } };

    for( const auto& [label, yaw, pitch] : views )
    {
        auto* b = new wxButton( viewBox->GetStaticBox(), wxID_ANY, label, wxDefaultPosition,
                                wxSize( 62, -1 ) );
        const double y = yaw, p = pitch;
        b->Bind( wxEVT_BUTTON, [this, y, p]( wxCommandEvent& ) { m_view->SetView( y, p ); } );
        viewBox->Add( b, 0, wxRIGHT, 4 );
    }

    col->Add( viewBox, 0, wxEXPAND | wxALL, 6 );

    // Boards
    auto* boardBox = new wxStaticBoxSizer( wxVERTICAL, side, _( "Boards" ) );
    m_boards = new wxListCtrl( boardBox->GetStaticBox(), wxID_ANY, wxDefaultPosition,
                               wxSize( -1, 110 ), wxLC_REPORT | wxLC_SINGLE_SEL );
    m_boards->EnableCheckBoxes( true );
    m_boards->AppendColumn( _( "Board" ), wxLIST_FORMAT_LEFT, 110 );
    m_boards->AppendColumn( _( "Placement" ), wxLIST_FORMAT_LEFT, 220 );
    boardBox->Add( m_boards, 1, wxEXPAND );
    col->Add( boardBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    // Connector mate
    auto* mateBox = new wxStaticBoxSizer( wxVERTICAL, side, _( "Connector Mate" ) );
    wxWindow* mb = mateBox->GetStaticBox();
    m_mateTitle = new wxStaticText( mb, wxID_ANY, _( "Select a board" ) );
    m_mateTitle->SetFont( m_mateTitle->GetFont().Bold() );
    mateBox->Add( m_mateTitle, 0, wxBOTTOM, 6 );

    auto* mg = new wxFlexGridSizer( 2, 4, 6 );
    mg->AddGrowableCol( 1 );
    m_fixed = new wxChoice( mb, wxID_ANY );
    m_moving = new wxChoice( mb, wxID_ANY );
    m_standoff = spin( mb, -100, 100, 0.1 );
    m_offsetX = spin( mb, -500, 500, 0.1 );
    m_offsetY = spin( mb, -500, 500, 0.1 );
    m_rotate = new wxChoice( mb, wxID_ANY );

    for( const wxString& r : { wxT( "0°" ), wxT( "90°" ), wxT( "180°" ), wxT( "270°" ) } )
        m_rotate->Append( r );

    m_flip = new wxCheckBox( mb, wxID_ANY, _( "Flip (mate through the board)" ) );

    mg->Add( new wxStaticText( mb, wxID_ANY, _( "Mates onto:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    mg->Add( m_fixed, 1, wxEXPAND );
    mg->Add( new wxStaticText( mb, wxID_ANY, _( "With connector:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    mg->Add( m_moving, 1, wxEXPAND );
    mg->Add( new wxStaticText( mb, wxID_ANY, _( "Standoff (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
    mg->Add( m_standoff, 0 );
    mg->Add( new wxStaticText( mb, wxID_ANY, _( "Offset X / Y (mm):" ) ), 0, wxALIGN_CENTER_VERTICAL );
    auto* off = new wxBoxSizer( wxHORIZONTAL );
    off->Add( m_offsetX, 0, wxRIGHT, 4 );
    off->Add( m_offsetY, 0 );
    mg->Add( off );
    mg->Add( new wxStaticText( mb, wxID_ANY, _( "Rotate about axis:" ) ), 0, wxALIGN_CENTER_VERTICAL );
    mg->Add( m_rotate, 0 );
    mateBox->Add( mg, 0, wxEXPAND );
    mateBox->Add( m_flip, 0, wxTOP, 6 );

    auto* mateButtons = new wxBoxSizer( wxHORIZONTAL );
    auto* apply = new wxButton( mb, wxID_ANY, _( "Apply Mate" ) );
    auto* remove = new wxButton( mb, wxID_ANY, _( "Remove Mate" ) );
    mateButtons->Add( apply, 0, wxRIGHT, 6 );
    mateButtons->Add( remove, 0 );
    mateBox->Add( mateButtons, 0, wxTOP, 8 );
    col->Add( mateBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    // Placement
    auto* placeBox = new wxStaticBoxSizer( wxVERTICAL, side, _( "Placement (unmated boards)" ) );
    wxWindow* pb = placeBox->GetStaticBox();
    auto* pg = new wxFlexGridSizer( 4, 4, 6 );
    const wxString placeLabels[6] = { wxT( "X" ), wxT( "Y" ), wxT( "Z" ),
                                      wxT( "Rx°" ), wxT( "Ry°" ), wxT( "Rz°" ) };

    for( int k = 0; k < 6; ++k )
    {
        m_place[k] = spin( pb, k < 3 ? -1000 : -360, k < 3 ? 1000 : 360, k < 3 ? 1.0 : 15.0 );
        pg->Add( new wxStaticText( pb, wxID_ANY, placeLabels[k] ), 0, wxALIGN_CENTER_VERTICAL );
        pg->Add( m_place[k], 0 );
    }

    placeBox->Add( pg, 0 );
    auto* applyPlace = new wxButton( pb, wxID_ANY, _( "Apply Placement" ) );
    placeBox->Add( applyPlace, 0, wxTOP, 6 );
    col->Add( placeBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    // Interference
    auto* hitBox = new wxStaticBoxSizer( wxVERTICAL, side, _( "3D Interference" ) );
    wxWindow* hb = hitBox->GetStaticBox();
    m_hitSummary = new wxStaticText( hb, wxID_ANY, wxEmptyString );
    hitBox->Add( m_hitSummary, 0, wxBOTTOM, 4 );
    m_hitList = new wxListCtrl( hb, wxID_ANY, wxDefaultPosition, wxSize( -1, 150 ),
                                wxLC_REPORT | wxLC_SINGLE_SEL );
    m_hitList->AppendColumn( _( "Kind" ), wxLIST_FORMAT_LEFT, 80 );
    m_hitList->AppendColumn( _( "Between" ), wxLIST_FORMAT_LEFT, 180 );
    m_hitList->AppendColumn( _( "Amount" ), wxLIST_FORMAT_LEFT, 80 );
    hitBox->Add( m_hitList, 1, wxEXPAND );
    auto* hitButtons = new wxBoxSizer( wxHORIZONTAL );
    auto* check = new wxButton( hb, wxID_ANY, _( "Check Interference" ) );
    auto* step = new wxButton( hb, wxID_ANY, _( "Export STEP..." ) );
    hitButtons->Add( check, 0, wxRIGHT, 6 );
    hitButtons->Add( step, 0 );
    hitBox->Add( hitButtons, 0, wxTOP, 6 );
    col->Add( hitBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    side->SetSizer( col );
    main->Add( side, 0, wxEXPAND );
    SetSizer( main );

    m_boards->Bind( wxEVT_LIST_ITEM_SELECTED, &MB_ASSEMBLY_PANEL::onBoardSelected, this );
    m_boards->Bind( wxEVT_LIST_ITEM_CHECKED, &MB_ASSEMBLY_PANEL::onBoardChecked, this );
    m_boards->Bind( wxEVT_LIST_ITEM_UNCHECKED, &MB_ASSEMBLY_PANEL::onBoardChecked, this );
    apply->Bind( wxEVT_BUTTON, &MB_ASSEMBLY_PANEL::onApplyMate, this );
    remove->Bind( wxEVT_BUTTON, &MB_ASSEMBLY_PANEL::onRemoveMate, this );
    applyPlace->Bind( wxEVT_BUTTON, &MB_ASSEMBLY_PANEL::onApplyPlacement, this );
    m_hitList->Bind( wxEVT_LIST_ITEM_SELECTED, &MB_ASSEMBLY_PANEL::onHitSelected, this );
    check->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& ) { Rebuild( true ); } );
    step->Bind( wxEVT_BUTTON, [this]( wxCommandEvent& ) { ExportStep(); } );
}


void MB_ASSEMBLY_PANEL::SetDesign( MB_SYSTEM* aSystem, MB_ASSEMBLY* aAssembly,
                                   const MB_LIVE* aLive, MB_GEOMETRY_CACHE* aCache )
{
    m_system = aSystem;
    m_assembly = aAssembly;
    m_live = aLive;
    m_cache = aCache;
}


std::string MB_ASSEMBLY_PANEL::selectedBoard() const
{
    const long sel = m_boards->GetNextItem( -1, wxLIST_NEXT_ALL, wxLIST_STATE_SELECTED );
    return sel >= 0 ? m_boards->GetItemText( sel ).ToStdString() : std::string();
}


void MB_ASSEMBLY_PANEL::Rebuild( bool aCheckInterference )
{
    if( !m_system || !m_assembly || !m_live || !m_cache )
        return;

    wxBusyCursor busy;
    m_resolved = MbResolveAssembly( *m_assembly, *m_system, *m_live );

    try
    {
        for( const MB_RESOLVED_BOARD& b : m_resolved.boards )
            m_cache->Get( b.module, b.pcb );

        if( aCheckInterference )
        {
            m_hits = MbCheckInterference( m_resolved, *m_assembly,
                                          [this]( const MB_RESOLVED_BOARD& b ) -> const MB_BOARD_GEOMETRY&
                                          { return m_cache->Get( b.module, b.pcb ); } );
        }
    }
    catch( const std::exception& e )
    {
        if( OnStatus )
            OnStatus( wxString::FromUTF8( e.what() ) );
    }

    m_selectedHit = -1;
    fillBoards();
    fillInterference();
    updateScene();
}


void MB_ASSEMBLY_PANEL::fillBoards()
{
    std::string keep = selectedBoard();

    // First time round, select the first mated board so its mate controls are shown.
    if( keep.empty() )
    {
        for( const MB_RESOLVED_BOARD& b : m_resolved.boards )
        {
            if( b.mate )
            {
                keep = b.module;
                break;
            }
        }
    }

    m_boards->DeleteAllItems();
    long row = 0;

    for( const MB_RESOLVED_BOARD& b : m_resolved.boards )
    {
        m_boards->InsertItem( row, wxString::FromUTF8( b.module ) );
        wxString placement;

        if( b.mate )
        {
            placement = wxString::Format( _( "%s -> %s %s, %.2f mm" ),
                                          wxString::FromUTF8( b.mate->moving_entry ),
                                          wxString::FromUTF8( b.mate->fixed_module ),
                                          wxString::FromUTF8( b.mate->fixed_entry ),
                                          b.mate->standoff_mm );
        }
        else
        {
            std::array<double, 3> t, r;
            MbDecomposeTransform( b.transform, t, r );
            placement = wxString::Format( _( "fixed at %.1f, %.1f, %.1f" ), t[0], t[1], t[2] );
        }

        m_boards->SetItem( row, 1, placement );
        m_boards->CheckItem( row, b.visible );

        if( b.module == keep )
            m_boards->SetItemState( row, wxLIST_STATE_SELECTED, wxLIST_STATE_SELECTED );

        row++;
    }

    for( const std::string& err : m_resolved.errors )
    {
        if( OnStatus )
            OnStatus( wxString::FromUTF8( err ) );
    }

    fillMateControls();
}


void MB_ASSEMBLY_PANEL::fillMateControls()
{
    const std::string board = selectedBoard();
    m_fixed->Clear();
    m_moving->Clear();
    m_fixedChoices.clear();

    if( board.empty() || !m_system )
    {
        m_mateTitle->SetLabel( _( "Select a board to mate or place it" ) );
        return;
    }

    for( const MB_MODULE& m : m_system->modules )
    {
        if( m.name == board )
        {
            for( const MB_ENTRY& e : m.entries )
                m_moving->Append( wxString::FromUTF8( e.ref + "  (" + e.value + ")" ) );

            continue;
        }

        for( const MB_ENTRY& e : m.entries )
        {
            m_fixedChoices.emplace_back( m.name, e.ref );
            m_fixed->Append( wxString::FromUTF8( m.name + " " + e.ref + "  (" + e.value + ")" ) );
        }
    }

    const MB_MATE* mate = m_assembly->MateForMoving( board );
    m_mateTitle->SetLabel( mate ? wxString::Format( _( "%s is mated" ), wxString::FromUTF8( board ) )
                                : wxString::Format( _( "%s is placed explicitly" ),
                                                    wxString::FromUTF8( board ) ) );

    MB_MATE defaults;
    const MB_MATE& m = mate ? *mate : defaults;

    for( size_t i = 0; i < m_fixedChoices.size(); ++i )
    {
        if( mate && m_fixedChoices[i] == std::make_pair( m.fixed_module, m.fixed_entry ) )
            m_fixed->SetSelection( int( i ) );
    }

    if( m_fixed->GetSelection() == wxNOT_FOUND && m_fixed->GetCount() )
        m_fixed->SetSelection( 0 );

    if( const MB_MODULE* mod = m_system->FindModule( board ) )
    {
        for( size_t i = 0; i < mod->entries.size(); ++i )
        {
            if( mod->entries[i].ref == m.moving_entry )
                m_moving->SetSelection( int( i ) );
        }
    }

    if( m_moving->GetSelection() == wxNOT_FOUND && m_moving->GetCount() )
        m_moving->SetSelection( 0 );

    m_standoff->SetValue( m.standoff_mm );
    m_offsetX->SetValue( m.offset_x_mm );
    m_offsetY->SetValue( m.offset_y_mm );
    m_rotate->SetSelection( int( std::lround( std::fmod( m.rotate_deg + 360.0, 360.0 ) / 90.0 ) ) % 4 );
    m_flip->SetValue( m.flip );

    const MB_PLACEMENT* p = m_assembly->FindPlacement( board );
    std::array<double, 3> t{ 0, 0, 0 }, r{ 0, 0, 0 };

    if( p )
    {
        t = p->translation;
        r = p->rotation;
    }

    for( int k = 0; k < 3; ++k )
    {
        m_place[k]->SetValue( t[k] );
        m_place[k + 3]->SetValue( r[k] );
        m_place[k]->Enable( !mate );
        m_place[k + 3]->Enable( !mate );
    }
}


void MB_ASSEMBLY_PANEL::fillInterference()
{
    m_hitList->DeleteAllItems();
    int collisions = 0, clearances = 0, mated = 0;
    long row = 0;

    for( const MB_INTERFERENCE& hit : m_hits )
    {
        wxString kind, amount;
        wxColour colour;

        switch( hit.kind )
        {
        case MB_INTERFERENCE_KIND::COLLISION:
            kind = _( "Collision" );
            amount = wxString::Format( wxT( "%.1f mm³" ), hit.volume_mm3 );
            colour = wxColour( 255, 205, 205 );
            collisions++;
            break;

        case MB_INTERFERENCE_KIND::BOARD_CLEARANCE:
            kind = _( "Clearance" );
            amount = wxString::Format( wxT( "%.2f mm" ), hit.distance_mm );
            colour = wxColour( 255, 235, 200 );
            clearances++;
            break;

        case MB_INTERFERENCE_KIND::MATED:
            kind = _( "Mated" );
            amount = wxString::Format( wxT( "%.1f mm³" ), hit.volume_mm3 );
            colour = wxColour( 215, 240, 215 );
            mated++;
            break;
        }

        m_hitList->InsertItem( row, kind );
        m_hitList->SetItem( row, 1, wxString::FromUTF8( hit.board_a + " " + hit.part_a + " ↔ "
                                                        + hit.board_b + " " + hit.part_b ) );
        m_hitList->SetItem( row, 2, amount );
        m_hitList->SetItemBackgroundColour( row, colour );
        row++;
    }

    m_hitSummary->SetLabel( wxString::Format( _( "%d collision(s), %d clearance violation(s), "
                                                 "%d mated pair(s)" ),
                                              collisions, clearances, mated ) );
    m_hitSummary->SetForegroundColour( collisions ? wxColour( 190, 0, 0 ) : wxColour( 0, 120, 0 ) );
}


void MB_ASSEMBLY_PANEL::updateScene()
{
    if( !m_cache )
        return;

    std::set<std::pair<std::string, std::string>> hot, mated;
    std::vector<MB_RENDER_OVERLAY>                overlays;
    std::vector<std::pair<wxString, std::array<double, 3>>> labels;

    for( size_t i = 0; i < m_hits.size(); ++i )
    {
        const MB_INTERFERENCE& hit = m_hits[i];

        if( hit.kind == MB_INTERFERENCE_KIND::MATED )
        {
            mated.insert( { hit.board_a, hit.part_a } );
            mated.insert( { hit.board_b, hit.part_b } );
            continue;
        }

        if( hit.kind != MB_INTERFERENCE_KIND::COLLISION )
            continue;

        if( m_selectedHit < 0 || m_selectedHit == int( i ) )
        {
            hot.insert( { hit.board_a, hit.part_a } );
            hot.insert( { hit.board_b, hit.part_b } );
            overlays.push_back( MbOverlayFromShape( hit.overlap, { 255, 25, 25 } ) );
            labels.emplace_back( wxString::FromUTF8( "⚠ " + hit.part_a + " ↔ " + hit.board_b + " "
                                                     + hit.part_b ),
                                 hit.location );
        }
    }

    std::vector<MB_RENDER_ITEM> items;
    const std::string           selected = selectedBoard();

    for( const MB_RESOLVED_BOARD& b : m_resolved.boards )
    {
        if( !b.visible )
            continue;

        const MB_BOARD_GEOMETRY* g = nullptr;

        try
        {
            g = &m_cache->Get( b.module, b.pcb );
        }
        catch( const std::exception& )
        {
            continue;
        }

        std::array<double, 3> lo{ 1e300, 1e300, 1e300 }, hi{ -1e300, -1e300, -1e300 };

        for( const MB_PART& part : g->parts )
        {
            MB_RENDER_ITEM item;
            item.part = &part;
            item.transform = b.transform;

            if( hot.count( { b.module, part.name } ) )
            {
                item.tint = { 235, 50, 40 };
                item.tint_amount = 0.55f;
            }
            else if( mated.count( { b.module, part.name } ) )
            {
                item.tint = { 60, 200, 90 };
                item.tint_amount = 0.30f;
            }
            else if( b.module == selected && part.board_body )
            {
                item.tint = { 70, 140, 255 };
                item.tint_amount = 0.25f;
            }

            if( part.board_body )
            {
                for( int k = 0; k < 3; ++k )
                {
                    lo[k] = std::min( lo[k], part.box_min[k] );
                    hi[k] = std::max( hi[k], part.box_max[k] );
                }
            }

            items.push_back( item );
        }

        if( lo[0] < hi[0] )
        {
            gp_XYZ top( ( lo[0] + hi[0] ) / 2, ( lo[1] + hi[1] ) / 2, hi[2] );
            b.transform.Transforms( top );
            labels.emplace_back( wxString::FromUTF8( b.module ), std::array<double, 3>{ top.X(), top.Y(), top.Z() } );
        }
    }

    m_view->SetScene( std::move( items ), std::move( overlays ), std::move( labels ) );
}


void MB_ASSEMBLY_PANEL::onBoardSelected( wxListEvent& )
{
    fillMateControls();
    updateScene();
}


void MB_ASSEMBLY_PANEL::onBoardChecked( wxListEvent& aEvent )
{
    const std::string board = m_boards->GetItemText( aEvent.GetIndex() ).ToStdString();
    MB_PLACEMENT*     p = m_assembly->FindPlacement( board );

    if( !p )
    {
        m_assembly->boards.push_back( MB_PLACEMENT{ board } );
        p = &m_assembly->boards.back();
    }

    p->visible = m_boards->IsItemChecked( aEvent.GetIndex() );

    for( MB_RESOLVED_BOARD& b : m_resolved.boards )
    {
        if( b.module == board )
            b.visible = p->visible;
    }

    if( OnModified )
        OnModified();

    updateScene();
}


void MB_ASSEMBLY_PANEL::onApplyMate( wxCommandEvent& )
{
    const std::string board = selectedBoard();
    const MB_MODULE*  module = m_system ? m_system->FindModule( board ) : nullptr;

    if( !module || m_fixed->GetSelection() < 0 || m_moving->GetSelection() < 0 )
        return;

    MB_MATE* mate = m_assembly->MateForMoving( board );

    if( !mate )
    {
        m_assembly->mates.push_back( MB_MATE{} );
        mate = &m_assembly->mates.back();
        mate->uuid = MbNewUuid();
    }

    std::tie( mate->fixed_module, mate->fixed_entry ) = m_fixedChoices[m_fixed->GetSelection()];
    mate->moving_module = board;
    mate->moving_entry = module->entries[m_moving->GetSelection()].ref;
    mate->standoff_mm = m_standoff->GetValue();
    mate->offset_x_mm = m_offsetX->GetValue();
    mate->offset_y_mm = m_offsetY->GetValue();
    mate->rotate_deg = 90.0 * m_rotate->GetSelection();
    mate->flip = m_flip->GetValue();

    if( OnModified )
        OnModified();

    Rebuild( true );
}


void MB_ASSEMBLY_PANEL::onRemoveMate( wxCommandEvent& )
{
    const std::string board = selectedBoard();
    std::erase_if( m_assembly->mates, [&]( const MB_MATE& m ) { return m.moving_module == board; } );

    if( OnModified )
        OnModified();

    Rebuild( true );
}


void MB_ASSEMBLY_PANEL::onApplyPlacement( wxCommandEvent& )
{
    const std::string board = selectedBoard();

    if( board.empty() )
        return;

    MB_PLACEMENT* p = m_assembly->FindPlacement( board );

    if( !p )
    {
        m_assembly->boards.push_back( MB_PLACEMENT{ board } );
        p = &m_assembly->boards.back();
    }

    for( int k = 0; k < 3; ++k )
    {
        p->translation[k] = m_place[k]->GetValue();
        p->rotation[k] = m_place[k + 3]->GetValue();
    }

    if( OnModified )
        OnModified();

    Rebuild( true );
}


void MB_ASSEMBLY_PANEL::onHitSelected( wxListEvent& aEvent )
{
    m_selectedHit = int( aEvent.GetIndex() );
    updateScene();
}


void MB_ASSEMBLY_PANEL::ExportStep()
{
    if( !m_system || !m_cache )
        return;

    wxFileDialog dlg( this, _( "Export Assembly STEP" ), wxEmptyString,
                      wxString::FromUTF8( m_system->name ) + wxT( ".step" ),
                      _( "STEP files (*.step;*.stp)|*.step;*.stp" ), wxFD_SAVE | wxFD_OVERWRITE_PROMPT );

    if( dlg.ShowModal() != wxID_OK )
        return;

    wxBusyCursor busy;
    WX_STRING_REPORTER reporter;
    const bool ok = MbExportAssemblyStep( m_resolved, m_system->name,
                                          dlg.GetPath().ToStdString(), *m_cache, &reporter );

    if( OnStatus )
    {
        OnStatus( ok ? wxString::Format( _( "Exported %s" ), dlg.GetPath() )
                     : _( "Assembly STEP export failed" ) );
    }
}
