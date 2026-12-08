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

#include "mb_asm_frame.h"

#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/listctrl.h>
#include <wx/msgdlg.h>
#include <wx/panel.h>
#include <wx/sizer.h>
#include <wx/spinctrl.h>
#include <wx/splitter.h>
#include <wx/statbox.h>
#include <wx/stattext.h>
#include <wx/stdpaths.h>
#include <wx/utils.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>

namespace MULTIBOARD
{

namespace
{

constexpr double PI = 3.14159265358979323846;

using V3 = std::array<double, 3>;

V3 Sub( const V3& a, const V3& b ) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
double Dot( const V3& a, const V3& b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3 Cross( const V3& a, const V3& b )
{
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}
V3 Normalize( const V3& v )
{
    const double n = std::sqrt( Dot( v, v ) );
    if( n < 1e-12 )
        return { 0, 0, 1 };
    return { v[0] / n, v[1] / n, v[2] / n };
}

wxColour ShadeColor( const wxColour& aBase, double aIntensity, unsigned char aAlpha = 255 )
{
    auto clamp8 = []( double v ) -> unsigned char
    { return static_cast<unsigned char>( std::clamp( v, 0.0, 255.0 ) ); };
    return wxColour( clamp8( aBase.Red() * aIntensity ), clamp8( aBase.Green() * aIntensity ),
                     clamp8( aBase.Blue() * aIntensity ), aAlpha );
}

} // namespace

// ============================================================================
// Interactive Shaded 3D Multi-Board Viewport (Software Z-Sorted Perspective)
// ============================================================================

class MB_ASM_VIEWPORT : public wxPanel
{
public:
    MB_ASM_VIEWPORT( wxWindow* aParent, MB_ASM_FRAME* aOwner ) :
            wxPanel( aParent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxFULL_REPAINT_ON_RESIZE ),
            m_owner( aOwner )
    {
        SetBackgroundStyle( wxBG_STYLE_PAINT );
        Bind( wxEVT_PAINT, &MB_ASM_VIEWPORT::OnPaint, this );
        Bind( wxEVT_LEFT_DOWN, &MB_ASM_VIEWPORT::OnMouseDown, this );
        Bind( wxEVT_LEFT_UP, &MB_ASM_VIEWPORT::OnMouseUp, this );
        Bind( wxEVT_MOTION, &MB_ASM_VIEWPORT::OnMotion, this );
        Bind( wxEVT_MOUSEWHEEL, &MB_ASM_VIEWPORT::OnWheel, this );
    }

    void SetCamera( double aYawDeg, double aPitchDeg )
    {
        m_yawDeg = aYawDeg;
        m_pitchDeg = aPitchDeg;
        Refresh();
    }

private:
    struct FACE_3D
    {
        std::array<V3, 4> pts;
        wxColour          fill;
        wxColour          stroke;
        double            strokeWidth = 1.0;
        double            depth = 0.0;
        bool              isCollision = false;
    };

    V3 WorldToCam( const V3& aPt, const V3& aCenter ) const
    {
        V3 p = Sub( aPt, aCenter );
        const double yaw = m_yawDeg * PI / 180.0;
        const double pitch = m_pitchDeg * PI / 180.0;
        const double cy = std::cos( yaw ), sy = std::sin( yaw );
        const double cp = std::cos( pitch ), sp = std::sin( pitch );

        // Rotate around Z (yaw), then around X (pitch)
        const double x1 = cy * p[0] - sy * p[1];
        const double y1 = sy * p[0] + cy * p[1];
        const double z1 = p[2];

        const double x2 = x1;
        const double y2 = cp * y1 - sp * z1;
        const double z2 = sp * y1 + cp * z1;
        return { x2, y2, z2 };
    }

    wxPoint2DDouble Project( const V3& aCamPt, const wxSize& aSz, double aScale ) const
    {
        const double fovDist = 360.0;
        const double persp = fovDist / std::max( 40.0, fovDist - aCamPt[1] );
        return { aSz.x * 0.5 + aCamPt[0] * aScale * persp,
                 aSz.y * 0.52 - aCamPt[2] * aScale * persp };
    }

    void AddBoxFaces( std::vector<FACE_3D>& aFaces, const V3& aMin, const V3& aMax,
                      const MB_TRANSFORM_3D& aXform, const wxColour& aBaseColor,
                      const wxColour& aEdgeColor, unsigned char aAlpha, bool aIsCollision,
                      const V3& aCenter ) const
    {
        std::array<V3, 8> v;
        for( int m = 0; m < 8; ++m )
        {
            V3 local{ ( m & 1 ) ? aMax[0] : aMin[0], ( m & 2 ) ? aMax[1] : aMin[1],
                      ( m & 4 ) ? aMax[2] : aMin[2] };
            v[m] = TransformPoint( local, aXform );
        }

        // 6 faces (CCW outward)
        static const int idx[6][4] = {
            { 4, 5, 7, 6 }, // +Z top
            { 0, 2, 3, 1 }, // -Z bottom
            { 0, 1, 5, 4 }, // -Y front
            { 2, 6, 7, 3 }, // +Y back
            { 0, 4, 6, 2 }, // -X left
            { 1, 3, 7, 5 }  // +X right
        };

        const V3 lightDir = Normalize( { 0.45, -0.55, 0.72 } );

        for( int f = 0; f < 6; ++f )
        {
            FACE_3D face;
            double  avgY = 0.0;
            for( int k = 0; k < 4; ++k )
            {
                face.pts[k] = WorldToCam( v[idx[f][k]], aCenter );
                avgY += face.pts[k][1];
            }
            face.depth = avgY * 0.25;

            V3 n = Normalize( Cross( Sub( v[idx[f][1]], v[idx[f][0]] ),
                                     Sub( v[idx[f][2]], v[idx[f][0]] ) ) );
            double diff = std::max( 0.0, Dot( n, lightDir ) );
            double intensity = 0.48 + 0.58 * diff;
            if( f == 0 )
                intensity = std::min( 1.12, intensity + 0.08 );

            face.fill = ShadeColor( aBaseColor, intensity, aAlpha );
            face.stroke = aEdgeColor;
            face.strokeWidth = aIsCollision ? 1.8 : 0.85;
            face.isCollision = aIsCollision;
            aFaces.push_back( std::move( face ) );
        }
    }

    void OnPaint( wxPaintEvent& )
    {
        wxAutoBufferedPaintDC              dc( this );
        std::unique_ptr<wxGraphicsContext> gc( wxGraphicsContext::Create( dc ) );
        if( !gc )
            return;

        const wxSize sz = GetClientSize();

        // Studio dark gradient background (KiCad 3D viewer style)
        wxGraphicsBrush bg = gc->CreateLinearGradientBrush(
                0, 0, 0, sz.y, wxColour( 24, 32, 46 ), wxColour( 48, 60, 80 ) );
        gc->SetBrush( bg );
        gc->SetPen( *wxTRANSPARENT_PEN );
        gc->DrawRectangle( 0, 0, sz.x, sz.y );

        const auto& asmb = m_owner->Assembly();
        const auto& geoms = m_owner->Geometries();

        // Compute world bounding center for framing
        V3     wMin{ 1e9, 1e9, 1e9 }, wMax{ -1e9, -1e9, -1e9 };
        bool   hasAny = false;
        for( const auto& inst : asmb.instances )
        {
            auto it = geoms.find( inst.id );
            if( it == geoms.end() || !it->second.valid )
                continue;
            const auto& g = it->second;
            for( int mask = 0; mask < 8; ++mask )
            {
                V3 pt{ ( mask & 1 ) ? g.max_x_mm : g.min_x_mm,
                       ( mask & 2 ) ? -g.min_y_mm : -g.max_y_mm,
                       ( mask & 4 ) ? 10.0 : -g.thickness_mm - 6.0 };
                V3 wp = TransformPoint( pt, inst.transform );
                for( int k = 0; k < 3; ++k )
                {
                    wMin[k] = std::min( wMin[k], wp[k] );
                    wMax[k] = std::max( wMax[k], wp[k] );
                }
                hasAny = true;
            }
        }
        V3 center{ 40.0, -25.0, 4.0 };
        double span = 90.0;
        if( hasAny )
        {
            center = { ( wMin[0] + wMax[0] ) * 0.5, ( wMin[1] + wMax[1] ) * 0.5,
                       ( wMin[2] + wMax[2] ) * 0.5 };
            span = std::max( { 40.0, wMax[0] - wMin[0], wMax[1] - wMin[1],
                               ( wMax[2] - wMin[2] ) * 1.5 } );
        }
        const double scale = ( std::min( sz.x, sz.y ) * 0.62 / span ) * m_zoom;

        // Subtle 3D floor grid
        gc->SetPen( wxPen( wxColour( 100, 116, 139, 60 ), 1 ) );
        const double floorZ = wMin[2] - 4.0;
        for( int g = -5; g <= 5; ++g )
        {
            double off = g * 15.0;
            auto   a1 = Project( WorldToCam( { center[0] - 75, center[1] + off, floorZ }, center ),
                                 sz, scale );
            auto   a2 = Project( WorldToCam( { center[0] + 75, center[1] + off, floorZ }, center ),
                                 sz, scale );
            gc->StrokeLine( a1.m_x, a1.m_y, a2.m_x, a2.m_y );

            auto b1 = Project( WorldToCam( { center[0] + off, center[1] - 75, floorZ }, center ),
                               sz, scale );
            auto b2 = Project( WorldToCam( { center[0] + off, center[1] + 75, floorZ }, center ),
                               sz, scale );
            gc->StrokeLine( b1.m_x, b1.m_y, b2.m_x, b2.m_y );
        }

        // Per-board soldermask palette (classic KiCad green, royal blue mezzanine, teal, purple)
        static const wxColour boardColors[] = {
            wxColour( 22, 118, 66 ),  // Classic PCB emerald green
            wxColour( 28, 88, 168 ),  // Daughterboard royal blue
            wxColour( 14, 116, 144 ), // Teal
            wxColour( 109, 40, 217 )  // Purple
        };

        std::vector<FACE_3D> faces;
        for( size_t i = 0; i < asmb.instances.size(); ++i )
        {
            const auto& inst = asmb.instances[i];
            auto        it = geoms.find( inst.id );
            if( it == geoms.end() || !it->second.valid )
                continue;
            const auto& g = it->second;
            const bool  sel = ( static_cast<int>( i ) == m_owner->m_selectedInst );
            wxColour    pcbCol = boardColors[i % 4];
            wxColour    edgeCol = sel ? wxColour( 250, 204, 21 ) : wxColour( 15, 23, 42 );

            // PCB substrate solid
            AddBoxFaces( faces, { g.min_x_mm, -g.max_y_mm, -g.thickness_mm },
                         { g.max_x_mm, -g.min_y_mm, 0.0 }, inst.transform, pcbCol, edgeCol, 255,
                         false, center );

            // Components (connectors, ICs, passives)
            for( const auto& comp : g.components )
            {
                const double hw = comp.width_mm * 0.5;
                const double hd = comp.depth_mm * 0.5;
                const double z0 = ( comp.side == "bottom" ) ? ( -g.thickness_mm - comp.height_mm )
                                                            : 0.0;
                const double z1 = ( comp.side == "bottom" ) ? -g.thickness_mm : comp.height_mm;

                wxColour cCol = wxColour( 45, 55, 72 ); // Dark IC package
                if( comp.is_connector )
                    cCol = wxColour( 30, 34, 42 ); // Shrouded black header housing
                else if( !comp.reference.empty() && comp.reference[0] == 'C' )
                    cCol = wxColour( 180, 128, 70 ); // Ceramic cap tan
                else if( !comp.reference.empty() && comp.reference[0] == 'R' )
                    cCol = wxColour( 55, 65, 81 ); // Resistor dark slate

                AddBoxFaces( faces, { comp.x_mm - hw, -comp.y_mm - hd, z0 },
                             { comp.x_mm + hw, -comp.y_mm + hd, z1 }, inst.transform, cCol,
                             wxColour( 15, 23, 42 ), 255, false, center );

                // Gold/brass header pin tips for connectors so mating is unmistakable
                if( comp.is_connector )
                {
                    const double pz0 = ( comp.side == "bottom" ) ? ( z0 - 1.5 ) : z1;
                    const double pz1 = ( comp.side == "bottom" ) ? z0 : ( z1 + 1.5 );
                    AddBoxFaces( faces, { comp.x_mm - hw * 0.65, -comp.y_mm - hd * 0.55, pz0 },
                                 { comp.x_mm + hw * 0.65, -comp.y_mm + hd * 0.55, pz1 },
                                 inst.transform, wxColour( 234, 179, 8 ), wxColour( 133, 77, 14 ),
                                 255, false, center );
                }
            }
        }

        // Collision overlap volumes (bright translucent red)
        MB_TRANSFORM_3D identity;
        for( const auto& col : m_owner->Collisions() )
        {
            V3 mn = col.overlap_min;
            V3 mx = col.overlap_max;
            for( int k = 0; k < 3; ++k )
            {
                if( mx[k] - mn[k] < 1.2 )
                {
                    double mid = ( mn[k] + mx[k] ) * 0.5;
                    mn[k] = mid - 0.6;
                    mx[k] = mid + 0.6;
                }
            }
            AddBoxFaces( faces, mn, mx, identity, wxColour( 239, 68, 68 ), wxColour( 254, 202, 202 ),
                         170, true, center );
        }

        // Painter's algorithm sort: back-to-front by camera Y depth (collision overlays last)
        std::sort( faces.begin(), faces.end(),
                   []( const FACE_3D& a, const FACE_3D& b )
                   {
                       if( a.isCollision != b.isCollision )
                           return !a.isCollision;
                       return a.depth < b.depth;
                   } );

        // Draw all faces
        for( const auto& f : faces )
        {
            wxGraphicsPath path = gc->CreatePath();
            auto           p0 = Project( f.pts[0], sz, scale );
            path.MoveToPoint( p0.m_x, p0.m_y );
            for( int k = 1; k < 4; ++k )
            {
                auto pk = Project( f.pts[k], sz, scale );
                path.AddLineToPoint( pk.m_x, pk.m_y );
            }
            path.CloseSubpath();
            gc->SetBrush( wxBrush( f.fill ) );
            gc->SetPen( wxPen( f.stroke, f.strokeWidth ) );
            gc->DrawPath( path );
        }

        // Draw board labels & mate standoff indicators
        wxFont lblFont( 9, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont subFont( 8, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL );

        for( size_t i = 0; i < asmb.instances.size(); ++i )
        {
            const auto& inst = asmb.instances[i];
            auto        it = geoms.find( inst.id );
            if( it == geoms.end() || !it->second.valid )
                continue;
            const auto& g = it->second;
            V3 anchorPt = TransformPoint( { g.min_x_mm + 4.0, -g.min_y_mm - 4.0, 2.5 },
                                          inst.transform );
            auto sp = Project( WorldToCam( anchorPt, center ), sz, scale );

            wxString txt = wxString::FromUTF8( inst.id );
            if( inst.fixed )
                txt += " [FIXED]";
            double tw = 0, th = 0;
            gc->SetFont( lblFont, *wxWHITE );
            gc->GetTextExtent( txt, &tw, &th );
            gc->SetBrush( wxBrush( wxColour( 15, 23, 42, 200 ) ) );
            gc->SetPen( wxPen( boardColors[i % 4], 1.5 ) );
            gc->DrawRoundedRectangle( sp.m_x - 4, sp.m_y - th - 4, tw + 10, th + 6, 4 );
            gc->DrawText( txt, sp.m_x + 1, sp.m_y - th - 1 );
        }

        // Draw ONE clean collision summary callout pill pointing to worst collision
        // (all individual red 3D overlap boxes are rendered above, and the full list is in the side panel)
        if( !m_owner->Collisions().empty() )
        {
            const auto& worst = *std::min_element(
                    m_owner->Collisions().begin(), m_owner->Collisions().end(),
                    []( const MB_COLLISION_INFO& a, const MB_COLLISION_INFO& b )
                    { return a.clearance_mm < b.clearance_mm; } );
            V3 mid{ ( worst.overlap_min[0] + worst.overlap_max[0] ) * 0.5,
                    ( worst.overlap_min[1] + worst.overlap_max[1] ) * 0.5,
                    worst.overlap_max[2] + 5.0 };
            auto     sp = Project( WorldToCam( mid, center ), sz, scale );
            wxString ctxt = wxString::Format( "! %zu 3D COLLISIONS (max %.2f mm: %s:%s <-> %s:%s)",
                                              m_owner->Collisions().size(), worst.clearance_mm,
                                              wxString::FromUTF8( worst.first_instance ),
                                              wxString::FromUTF8( worst.first_component ),
                                              wxString::FromUTF8( worst.second_instance ),
                                              wxString::FromUTF8( worst.second_component ) );
            double tw = 0, th = 0;
            gc->SetFont( lblFont, *wxWHITE );
            gc->GetTextExtent( ctxt, &tw, &th );
            gc->SetBrush( wxBrush( wxColour( 220, 38, 38, 240 ) ) );
            gc->SetPen( wxPen( wxColour( 254, 202, 202 ), 1.5 ) );
            gc->DrawRoundedRectangle( sp.m_x - tw * 0.5 - 8, sp.m_y - th - 6, tw + 16, th + 8, 4 );
            gc->DrawText( ctxt, sp.m_x - tw * 0.5, sp.m_y - th - 2 );
        }

        // HUD overlay (renderer & camera info)
        gc->SetFont( subFont, wxColour( 203, 213, 225 ) );
        gc->DrawText( wxString::Format(
                              "3D Multi-Board Assembly Viewport (Shaded Z-Sorted)  |  Yaw: %.0f deg  Pitch: %.0f deg  Zoom: %.2fx  |  Drag to orbit, scroll to zoom",
                              m_yawDeg, m_pitchDeg, m_zoom ),
                      12, sz.y - 24 );
    }

    void OnMouseDown( wxMouseEvent& aEvent )
    {
        m_dragging = true;
        m_lastPos = aEvent.GetPosition();
    }

    void OnMouseUp( wxMouseEvent& ) { m_dragging = false; }

    void OnMotion( wxMouseEvent& aEvent )
    {
        if( m_dragging && aEvent.Dragging() )
        {
            const wxPoint p = aEvent.GetPosition();
            m_yawDeg += ( p.x - m_lastPos.x ) * 0.6;
            m_pitchDeg = std::clamp( m_pitchDeg + ( p.y - m_lastPos.y ) * 0.5, -89.0, 89.0 );
            m_lastPos = p;
            Refresh();
        }
    }

    void OnWheel( wxMouseEvent& aEvent )
    {
        m_zoom = std::clamp( m_zoom * ( aEvent.GetWheelRotation() > 0 ? 1.12 : 0.89 ), 0.4, 4.0 );
        Refresh();
    }

    MB_ASM_FRAME* m_owner = nullptr;
    double        m_yawDeg = -36.0;
    double        m_pitchDeg = -28.0;
    double        m_zoom = 1.12;
    bool          m_dragging = false;
    wxPoint       m_lastPos;
};

// ============================================================================
// MB_ASM_FRAME
// ============================================================================

MB_ASM_FRAME::MB_ASM_FRAME( wxWindow* aParent, const std::filesystem::path& aFilePath ) :
        wxFrame( aParent, wxID_ANY, _( "KiCad Multi-Board 3D Assembly Workspace" ),
                 wxDefaultPosition, wxSize( 1380, 840 ) )
{
    auto* root = new wxBoxSizer( wxVERTICAL );

    // Top toolbar
    auto* bar = new wxPanel( this );
    bar->SetBackgroundColour( wxColour( 15, 23, 42 ) );
    auto* barSizer = new wxBoxSizer( wxHORIZONTAL );

    auto addBtn = [&]( const wxString& label, void ( MB_ASM_FRAME::*fn )( wxCommandEvent& ) )
    {
        auto* b = new wxButton( bar, wxID_ANY, label );
        b->Bind( wxEVT_BUTTON, fn, this );
        barSizer->Add( b, 0, wxALL | wxALIGN_CENTER_VERTICAL, 4 );
        return b;
    };

    addBtn( _( "Open .kicad_mbasm..." ), &MB_ASM_FRAME::OnOpen );
    addBtn( _( "Save" ), &MB_ASM_FRAME::OnSave );
    addBtn( _( "Check 3D Collisions" ), &MB_ASM_FRAME::OnCheckCollisions );
    addBtn( _( "Export Unified STEP..." ), &MB_ASM_FRAME::OnExportStep );

    barSizer->AddStretchSpacer( 1 );

    auto addCamBtn = [&]( const wxString& label, double yaw, double pitch )
    {
        auto* b = new wxButton( bar, wxID_ANY, label );
        b->Bind( wxEVT_BUTTON, [this, yaw, pitch]( wxCommandEvent& ) { OnCameraPreset( yaw, pitch ); } );
        barSizer->Add( b, 0, wxALL | wxALIGN_CENTER_VERTICAL, 3 );
    };
    addCamBtn( _( "Iso" ), -36.0, -28.0 );
    addCamBtn( _( "Front" ), 0.0, -8.0 );
    addCamBtn( _( "Side" ), -90.0, -10.0 );
    addCamBtn( _( "Top" ), 0.0, -86.0 );

    bar->SetSizer( barSizer );
    root->Add( bar, 0, wxEXPAND );

    // Main splitter: 3D viewport on left, Inspector + Mating + Collisions on right
    auto* split = new wxSplitterWindow( this, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                        wxSP_LIVE_UPDATE | wxSP_3DSASH );
    m_viewport = new MB_ASM_VIEWPORT( split, this );

    auto* rightPanel = new wxPanel( split );
    auto* rightSizer = new wxBoxSizer( wxVERTICAL );

    // 1. Board Instances & 3D Transform
    auto* instBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel, _( "Board Instances & 3D Transform" ) );
    m_instList = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxSize( -1, 95 ),
                                 wxLC_REPORT | wxLC_SINGLE_SEL );
    m_instList->InsertColumn( 0, _( "Instance" ), wxLIST_FORMAT_LEFT, 115 );
    m_instList->InsertColumn( 1, _( "Anchor" ), wxLIST_FORMAT_LEFT, 55 );
    m_instList->InsertColumn( 2, _( "Translation (mm)" ), wxLIST_FORMAT_LEFT, 125 );
    m_instList->InsertColumn( 3, _( "Rotation (deg)" ), wxLIST_FORMAT_LEFT, 110 );
    instBox->Add( m_instList, 0, wxEXPAND | wxALL, 4 );

    auto* xfGrid = new wxFlexGridSizer( 2, 6, 4, 4 );
    auto  makeSpin = [&]( double mn, double mx, double inc )
    {
        auto* s = new wxSpinCtrlDouble( rightPanel, wxID_ANY );
        s->SetRange( mn, mx );
        s->SetIncrement( inc );
        s->SetDigits( 2 );
        s->SetMinSize( wxSize( 74, -1 ) );
        return s;
    };

    m_tx = makeSpin( -500, 500, 1.0 );
    m_ty = makeSpin( -500, 500, 1.0 );
    m_tz = makeSpin( -500, 500, 1.0 );
    m_rx = makeSpin( -180, 180, 5.0 );
    m_ry = makeSpin( -180, 180, 5.0 );
    m_rz = makeSpin( -180, 180, 5.0 );

    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Tx:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_tx, 1, wxEXPAND );
    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Ty:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_ty, 1, wxEXPAND );
    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Tz:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_tz, 1, wxEXPAND );
    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Rx:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_rx, 1, wxEXPAND );
    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Ry:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_ry, 1, wxEXPAND );
    xfGrid->Add( new wxStaticText( rightPanel, wxID_ANY, "Rz:" ), 0, wxALIGN_CENTER_VERTICAL );
    xfGrid->Add( m_rz, 1, wxEXPAND );
    instBox->Add( xfGrid, 0, wxEXPAND | wxLEFT | wxRIGHT, 4 );

    auto* btnApplyXf = new wxButton( rightPanel, wxID_ANY, _( "Apply Transform" ) );
    btnApplyXf->Bind( wxEVT_BUTTON, &MB_ASM_FRAME::OnApplyTransform, this );
    instBox->Add( btnApplyXf, 0, wxALL | wxALIGN_RIGHT, 4 );
    rightSizer->Add( instBox, 0, wxEXPAND | wxALL, 6 );

    // 2. Connector-to-Connector Mating Controls
    auto* mateBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel,
                                          _( "Connector-to-Connector Mating" ) );
    m_mateList = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxSize( -1, 78 ),
                                 wxLC_REPORT | wxLC_SINGLE_SEL );
    m_mateList->InsertColumn( 0, _( "Mate" ), wxLIST_FORMAT_LEFT, 72 );
    m_mateList->InsertColumn( 1, _( "From" ), wxLIST_FORMAT_LEFT, 120 );
    m_mateList->InsertColumn( 2, _( "To" ), wxLIST_FORMAT_LEFT, 120 );
    m_mateList->InsertColumn( 3, _( "Standoff" ), wxLIST_FORMAT_LEFT, 70 );
    mateBox->Add( m_mateList, 0, wxEXPAND | wxALL, 4 );

    auto* mateGrid = new wxFlexGridSizer( 3, 4, 4, 6 );
    m_standoff = makeSpin( -50.0, 200.0, 0.5 );
    m_offX = makeSpin( -100.0, 100.0, 0.5 );
    m_offY = makeSpin( -100.0, 100.0, 0.5 );
    m_rotDeg = makeSpin( -180.0, 180.0, 90.0 );
    m_flip = new wxCheckBox( rightPanel, wxID_ANY, _( "Flip (Face-to-Face)" ) );

    mateGrid->Add( new wxStaticText( rightPanel, wxID_ANY, _( "Standoff (mm):" ) ), 0,
                   wxALIGN_CENTER_VERTICAL );
    mateGrid->Add( m_standoff, 1, wxEXPAND );
    mateGrid->Add( new wxStaticText( rightPanel, wxID_ANY, _( "Rotate (deg):" ) ), 0,
                   wxALIGN_CENTER_VERTICAL );
    mateGrid->Add( m_rotDeg, 1, wxEXPAND );
    mateGrid->Add( new wxStaticText( rightPanel, wxID_ANY, _( "Offset X (mm):" ) ), 0,
                   wxALIGN_CENTER_VERTICAL );
    mateGrid->Add( m_offX, 1, wxEXPAND );
    mateGrid->Add( new wxStaticText( rightPanel, wxID_ANY, _( "Offset Y (mm):" ) ), 0,
                   wxALIGN_CENTER_VERTICAL );
    mateGrid->Add( m_offY, 1, wxEXPAND );
    mateBox->Add( mateGrid, 0, wxEXPAND | wxLEFT | wxRIGHT, 4 );

    auto* mateRow = new wxBoxSizer( wxHORIZONTAL );
    mateRow->Add( m_flip, 1, wxALIGN_CENTER_VERTICAL | wxLEFT, 4 );
    auto* btnApplyMate = new wxButton( rightPanel, wxID_ANY, _( "Apply Mate" ) );
    btnApplyMate->Bind( wxEVT_BUTTON, &MB_ASM_FRAME::OnApplyMate, this );
    mateRow->Add( btnApplyMate, 0, wxALL, 4 );
    mateBox->Add( mateRow, 0, wxEXPAND );
    rightSizer->Add( mateBox, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    // 3. 3D Collision / Interference Detection
    auto* colBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel,
                                         _( "3D Collision / Interference Detection" ) );
    m_collisionBanner = new wxStaticText( rightPanel, wxID_ANY, _( "0 collisions detected" ) );
    wxFont bf = m_collisionBanner->GetFont();
    bf.SetWeight( wxFONTWEIGHT_BOLD );
    m_collisionBanner->SetFont( bf );
    colBox->Add( m_collisionBanner, 0, wxALL, 4 );

    m_collisionList = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                      wxLC_REPORT | wxLC_SINGLE_SEL );
    m_collisionList->InsertColumn( 0, _( "Board A / Part" ), wxLIST_FORMAT_LEFT, 140 );
    m_collisionList->InsertColumn( 1, _( "Board B / Part" ), wxLIST_FORMAT_LEFT, 140 );
    m_collisionList->InsertColumn( 2, _( "Clearance (mm)" ), wxLIST_FORMAT_RIGHT, 110 );
    colBox->Add( m_collisionList, 1, wxEXPAND | wxALL, 4 );
    rightSizer->Add( colBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    rightPanel->SetSizer( rightSizer );

    split->SplitVertically( m_viewport, rightPanel, 900 );
    split->SetMinimumPaneSize( 410 );
    root->Add( split, 1, wxEXPAND );

    SetSizer( root );
    CreateStatusBar( 2 );

    m_instList->Bind( wxEVT_LIST_ITEM_SELECTED, &MB_ASM_FRAME::OnInstanceSelected, this );
    m_mateList->Bind( wxEVT_LIST_ITEM_SELECTED, &MB_ASM_FRAME::OnMateSelected, this );

    if( !aFilePath.empty() && std::filesystem::exists( aFilePath ) )
        LoadFile( aFilePath );
}

bool MB_ASM_FRAME::LoadFile( const std::filesystem::path& aPath )
{
    try
    {
        m_assembly = MB_ASSEMBLY::Load( aPath );
        m_filePath = std::filesystem::weakly_canonical( aPath );
        SetTitle( wxString::Format( _( "Multi-Board 3D Assembly — %s" ),
                                    wxString::FromUTF8( m_filePath.filename().string() ) ) );
        m_selectedInst = 0;
        m_selectedMate = 0;
        ReloadGeometries();
        ResolveAndRefresh();
        return true;
    }
    catch( const std::exception& e )
    {
        wxMessageBox( wxString::FromUTF8( e.what() ), _( "Load Error" ), wxOK | wxICON_ERROR, this );
        return false;
    }
}

bool MB_ASM_FRAME::SaveFile( const std::filesystem::path& aPath )
{
    try
    {
        m_assembly.Save( aPath );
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

void MB_ASM_FRAME::ReloadGeometries()
{
    m_geometries.clear();
    for( const auto& inst : m_assembly.instances )
    {
        const auto pcbPath = m_assembly.ResolvePath( inst.pcb_path );
        if( !pcbPath.empty() && std::filesystem::exists( pcbPath ) )
            m_geometries[inst.id] = ExtractPcbGeometry( pcbPath );
    }
}

void MB_ASM_FRAME::ResolveAndRefresh()
{
    std::vector<std::string> errors;
    ResolveConnectorMates( m_assembly, errors );
    m_collisions = CheckAssemblyInterferences( m_assembly, 0.0 );
    PopulateLists();
    LoadSelectedInstanceControls();
    LoadSelectedMateControls();

    if( m_collisions.empty() )
    {
        m_collisionBanner->SetLabel( _( "PASS: 0 3D collisions detected" ) );
        m_collisionBanner->SetForegroundColour( wxColour( 22, 101, 52 ) );
    }
    else
    {
        m_collisionBanner->SetLabel( wxString::Format(
                _( "INTERFERENCE: %zu 3D collision(s) detected!" ), m_collisions.size() ) );
        m_collisionBanner->SetForegroundColour( wxColour( 185, 28, 28 ) );
    }

    SetStatusText( wxString::Format( _( "Boards: %zu  |  Mates: %zu  |  Collisions: %zu" ),
                                     m_assembly.instances.size(), m_assembly.mates.size(),
                                     m_collisions.size() ),
                   0 );
    if( !errors.empty() )
        SetStatusText( wxString::FromUTF8( errors.front() ), 1 );
    else
        SetStatusText( _( "Connector mates resolved" ), 1 );

    if( m_viewport )
        m_viewport->Refresh();
}

void MB_ASM_FRAME::SetStandoffForTest( double aStandoffMm )
{
    if( !m_assembly.mates.empty() )
    {
        m_assembly.mates[0].standoff_mm = aStandoffMm;
        ResolveAndRefresh();
    }
}

void MB_ASM_FRAME::PopulateLists()
{
    m_instList->DeleteAllItems();
    for( size_t i = 0; i < m_assembly.instances.size(); ++i )
    {
        const auto& inst = m_assembly.instances[i];
        long        r = m_instList->InsertItem( static_cast<long>( i ), wxString::FromUTF8( inst.id ) );
        m_instList->SetItem( r, 1, inst.fixed ? _( "Fixed" ) : _( "Mated" ) );
        m_instList->SetItem( r, 2,
                             wxString::Format( "%.1f, %.1f, %.1f", inst.transform.translation_mm[0],
                                               inst.transform.translation_mm[1],
                                               inst.transform.translation_mm[2] ) );
        m_instList->SetItem( r, 3,
                             wxString::Format( "%.0f, %.0f, %.0f", inst.transform.rotation_deg[0],
                                               inst.transform.rotation_deg[1],
                                               inst.transform.rotation_deg[2] ) );
    }

    m_mateList->DeleteAllItems();
    for( size_t i = 0; i < m_assembly.mates.size(); ++i )
    {
        const auto& m = m_assembly.mates[i];
        long        r = m_mateList->InsertItem( static_cast<long>( i ), wxString::FromUTF8( m.id ) );
        m_mateList->SetItem( r, 1, wxString::FromUTF8( m.from_instance + ":" + m.from_connector ) );
        m_mateList->SetItem( r, 2, wxString::FromUTF8( m.to_instance + ":" + m.to_connector ) );
        m_mateList->SetItem( r, 3, wxString::Format( "%.2f mm", m.standoff_mm ) );
    }

    m_collisionList->DeleteAllItems();
    for( size_t i = 0; i < m_collisions.size(); ++i )
    {
        const auto& c = m_collisions[i];
        long        r = m_collisionList->InsertItem(
                static_cast<long>( i ),
                wxString::FromUTF8( c.first_instance + ":" + c.first_component ) );
        m_collisionList->SetItem(
                r, 1, wxString::FromUTF8( c.second_instance + ":" + c.second_component ) );
        m_collisionList->SetItem( r, 2, wxString::Format( "%.2f mm", c.clearance_mm ) );
        m_collisionList->SetItemBackgroundColour( r, wxColour( 254, 226, 226 ) );
        m_collisionList->SetItemTextColour( r, wxColour( 153, 27, 27 ) );
    }
}

void MB_ASM_FRAME::LoadSelectedInstanceControls()
{
    if( m_selectedInst < 0 || static_cast<size_t>( m_selectedInst ) >= m_assembly.instances.size() )
        return;
    const auto& inst = m_assembly.instances[m_selectedInst];
    m_tx->SetValue( inst.transform.translation_mm[0] );
    m_ty->SetValue( inst.transform.translation_mm[1] );
    m_tz->SetValue( inst.transform.translation_mm[2] );
    m_rx->SetValue( inst.transform.rotation_deg[0] );
    m_ry->SetValue( inst.transform.rotation_deg[1] );
    m_rz->SetValue( inst.transform.rotation_deg[2] );
}

void MB_ASM_FRAME::LoadSelectedMateControls()
{
    if( m_selectedMate < 0 || static_cast<size_t>( m_selectedMate ) >= m_assembly.mates.size() )
        return;
    const auto& m = m_assembly.mates[m_selectedMate];
    m_standoff->SetValue( m.standoff_mm );
    m_offX->SetValue( m.offset_x_mm );
    m_offY->SetValue( m.offset_y_mm );
    m_flip->SetValue( m.flip );
    m_rotDeg->SetValue( m.rotate_deg );
}

void MB_ASM_FRAME::OnOpen( wxCommandEvent& )
{
    wxFileDialog dlg( this, _( "Open Multi-Board 3D Assembly" ), wxEmptyString, wxEmptyString,
                      _( "Multi-Board Assembly (*.kicad_mbasm)|*.kicad_mbasm|All files|*.*" ),
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST );
    if( dlg.ShowModal() == wxID_OK )
        LoadFile( dlg.GetPath().ToStdString() );
}

void MB_ASM_FRAME::OnSave( wxCommandEvent& )
{
    if( m_filePath.empty() )
    {
        wxFileDialog dlg( this, _( "Save Multi-Board 3D Assembly" ), wxEmptyString,
                          "assembly.kicad_mbasm",
                          _( "Multi-Board Assembly (*.kicad_mbasm)|*.kicad_mbasm" ),
                          wxFD_SAVE | wxFD_OVERWRITE_PROMPT );
        if( dlg.ShowModal() != wxID_OK )
            return;
        m_filePath = dlg.GetPath().ToStdString();
    }
    SaveFile( m_filePath );
}

void MB_ASM_FRAME::OnApplyTransform( wxCommandEvent& )
{
    if( m_selectedInst < 0 || static_cast<size_t>( m_selectedInst ) >= m_assembly.instances.size() )
        return;
    auto& inst = m_assembly.instances[m_selectedInst];
    inst.transform.translation_mm = { m_tx->GetValue(), m_ty->GetValue(), m_tz->GetValue() };
    inst.transform.rotation_deg = { m_rx->GetValue(), m_ry->GetValue(), m_rz->GetValue() };
    m_collisions = CheckAssemblyInterferences( m_assembly, 0.0 );
    PopulateLists();
    m_viewport->Refresh();
}

void MB_ASM_FRAME::OnApplyMate( wxCommandEvent& )
{
    if( m_selectedMate < 0 || static_cast<size_t>( m_selectedMate ) >= m_assembly.mates.size() )
        return;
    auto& m = m_assembly.mates[m_selectedMate];
    m.standoff_mm = m_standoff->GetValue();
    m.offset_x_mm = m_offX->GetValue();
    m.offset_y_mm = m_offY->GetValue();
    m.flip = m_flip->GetValue();
    m.rotate_deg = m_rotDeg->GetValue();
    ResolveAndRefresh();
}

void MB_ASM_FRAME::OnCheckCollisions( wxCommandEvent& )
{
    ResolveAndRefresh();
}

void MB_ASM_FRAME::OnExportStep( wxCommandEvent& )
{
    if( m_filePath.empty() )
    {
        wxMessageBox( _( "Save the .kicad_mbasm assembly file before exporting STEP." ),
                      _( "Export STEP" ), wxOK | wxICON_INFORMATION, this );
        return;
    }
    SaveFile( m_filePath );

    wxFileDialog dlg( this, _( "Export Unified Multi-Board STEP" ), wxEmptyString,
                      wxString::FromUTF8( ( m_assembly.name.empty() ? "multiboard_assembly"
                                                                    : m_assembly.name )
                                          + ".step" ),
                      _( "STEP 3D Model (*.step;*.stp)|*.step;*.stp" ),
                      wxFD_SAVE | wxFD_OVERWRITE_PROMPT );
    if( dlg.ShowModal() != wxID_OK )
        return;

    const std::filesystem::path exeDir =
            std::filesystem::path( wxStandardPaths::Get().GetExecutablePath().ToStdString() )
                    .parent_path();
    const std::filesystem::path cliPath = exeDir / "kicad-cli";
    const wxString cmd = wxString::Format( "\"%s\" multiboard export-step \"%s\" -o \"%s\"",
                                           wxString::FromUTF8( cliPath.string() ),
                                           wxString::FromUTF8( m_filePath.string() ),
                                           dlg.GetPath() );
    wxArrayString out, err;
    long          rc = wxExecute( cmd, out, err, wxEXEC_SYNC );
    if( rc == 0 )
    {
        SetStatusText( wxString::Format( _( "Exported unified STEP: %s" ), dlg.GetPath() ), 0 );
        wxMessageBox( wxString::Format( _( "Unified multi-board STEP exported to:\n%s" ),
                                        dlg.GetPath() ),
                      _( "STEP Export Complete" ), wxOK | wxICON_INFORMATION, this );
    }
    else
    {
        wxString msg = _( "STEP export failed." );
        if( !err.empty() )
            msg += "\n" + err[0];
        wxMessageBox( msg, _( "STEP Export Error" ), wxOK | wxICON_ERROR, this );
    }
}

void MB_ASM_FRAME::OnCameraPreset( double aYawDeg, double aPitchDeg )
{
    if( m_viewport )
        m_viewport->SetCamera( aYawDeg, aPitchDeg );
}

void MB_ASM_FRAME::OnInstanceSelected( wxListEvent& aEvent )
{
    m_selectedInst = static_cast<int>( aEvent.GetIndex() );
    LoadSelectedInstanceControls();
    if( m_viewport )
        m_viewport->Refresh();
}

void MB_ASM_FRAME::OnMateSelected( wxListEvent& aEvent )
{
    m_selectedMate = static_cast<int>( aEvent.GetIndex() );
    LoadSelectedMateControls();
}

} // namespace MULTIBOARD
