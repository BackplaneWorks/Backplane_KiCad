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

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <IFSelect_ReturnStatus.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TDF_Label.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDocStd_Document.hxx>
#include <TopAbs_Orientation.hxx>
#include <TopAbs_ShapeEnum.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_ColorType.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Trsf.hxx>
#include <gp_Vec.hxx>

#include <wx/bitmap.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dcbuffer.h>
#include <wx/filedlg.h>
#include <wx/graphics.h>
#include <wx/image.h>
#include <wx/listctrl.h>
#include <wx/menu.h>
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
#include <limits>
#include <map>
#include <memory>
#include <set>

namespace MULTIBOARD
{

namespace
{

constexpr double PI = 3.14159265358979323846;
constexpr double DEG2RAD = PI / 180.0;

using V3 = std::array<double, 3>;

V3     Sub( const V3& a, const V3& b ) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
double Dot( const V3& a, const V3& b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3     Cross( const V3& a, const V3& b )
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

struct TRI_3D
{
    V3            v0, v1, v2;
    V3            normal;
    unsigned char r = 120, g = 120, b = 120;
};

struct STEP_MODEL_CACHE_ENTRY
{
    TopoDS_Shape        shape;
    std::vector<TRI_3D> triangles;
    bool                valid = false;
};

// Global session cache of loaded & tessellated OCCT STEP models
std::map<std::string, STEP_MODEL_CACHE_ENTRY>& GetStepModelCache()
{
    static std::map<std::string, STEP_MODEL_CACHE_ENTRY> cache;
    return cache;
}

const STEP_MODEL_CACHE_ENTRY& LoadOrGetStepModel( const std::string& aPath )
{
    auto& cache = GetStepModelCache();
    auto  it = cache.find( aPath );
    if( it != cache.end() )
        return it->second;

    STEP_MODEL_CACHE_ENTRY entry;
    if( !aPath.empty() && std::filesystem::exists( aPath ) )
    {
        Handle( TDocStd_Document ) doc = new TDocStd_Document( "StepView" );
        STEPCAFControl_Reader reader;
        reader.SetColorMode( true );
        reader.SetNameMode( true );
        if( reader.ReadFile( aPath.c_str() ) == IFSelect_RetDone && reader.Transfer( doc ) )
        {
            Handle( XCAFDoc_ShapeTool ) st = XCAFDoc_DocumentTool::ShapeTool( doc->Main() );
            Handle( XCAFDoc_ColorTool ) ct = XCAFDoc_DocumentTool::ColorTool( doc->Main() );
            TDF_LabelSequence roots;
            st->GetFreeShapes( roots );
            if( !roots.IsEmpty() )
            {
                entry.shape = st->GetShape( roots.Value( 1 ) );
                if( !entry.shape.IsNull() )
                {
                    BRepMesh_IncrementalMesh mesher( entry.shape, 0.35, false, 0.5, true );
                    mesher.Perform();

                    for( TopExp_Explorer exp( entry.shape, TopAbs_FACE ); exp.More(); exp.Next() )
                    {
                        const TopoDS_Face& face = TopoDS::Face( exp.Current() );
                        TopLoc_Location    loc;
                        Handle( Poly_Triangulation ) poly = BRep_Tool::Triangulation( face, loc );
                        if( poly.IsNull() )
                            continue;

                        unsigned char cr = 70, cg = 75, cb = 82;
                        Quantity_Color qcol;
                        if( ct->GetColor( face, XCAFDoc_ColorSurf, qcol )
                            || ct->GetColor( face, XCAFDoc_ColorGen, qcol )
                            || ct->GetColor( face, XCAFDoc_ColorCurv, qcol ) )
                        {
                            cr = static_cast<unsigned char>(
                                    std::clamp( qcol.Red() * 255.0, 0.0, 255.0 ) );
                            cg = static_cast<unsigned char>(
                                    std::clamp( qcol.Green() * 255.0, 0.0, 255.0 ) );
                            cb = static_cast<unsigned char>(
                                    std::clamp( qcol.Blue() * 255.0, 0.0, 255.0 ) );
                        }

                        const gp_Trsf tr = loc.Transformation();
                        const bool    rev = ( face.Orientation() == TopAbs_REVERSED );

                        for( int ti = 1; ti <= poly->NbTriangles(); ++ti )
                        {
                            int n1 = 0, n2 = 0, n3 = 0;
                            poly->Triangle( ti ).Get( n1, n2, n3 );
                            if( rev )
                                std::swap( n2, n3 );
                            gp_Pnt p0 = poly->Node( n1 ).Transformed( tr );
                            gp_Pnt p1 = poly->Node( n2 ).Transformed( tr );
                            gp_Pnt p2 = poly->Node( n3 ).Transformed( tr );
                            V3     a{ p0.X(), p0.Y(), p0.Z() };
                            V3     b{ p1.X(), p1.Y(), p1.Z() };
                            V3     c{ p2.X(), p2.Y(), p2.Z() };
                            V3     nm = Normalize( Cross( Sub( b, a ), Sub( c, a ) ) );
                            entry.triangles.push_back( { a, b, c, nm, cr, cg, cb } );
                        }
                    }
                    entry.valid = !entry.triangles.empty();
                }
            }
        }
    }

    auto [ins, ok] = cache.emplace( aPath, std::move( entry ) );
    return ins->second;
}

gp_Trsf MakeOcctTrsf( const MB_TRANSFORM_3D& aXf )
{
    gp_Trsf t;
    t.SetTranslation(
            gp_Vec( aXf.translation_mm[0], aXf.translation_mm[1], aXf.translation_mm[2] ) );
    gp_Trsf rz, ry, rx;
    rz.SetRotation( gp_Ax1( gp_Pnt(), gp_Dir( 0, 0, 1 ) ), aXf.rotation_deg[2] * DEG2RAD );
    ry.SetRotation( gp_Ax1( gp_Pnt(), gp_Dir( 0, 1, 0 ) ), aXf.rotation_deg[1] * DEG2RAD );
    rx.SetRotation( gp_Ax1( gp_Pnt(), gp_Dir( 1, 0, 0 ) ), aXf.rotation_deg[0] * DEG2RAD );
    return t * rz * ry * rx;
}

MB_TRANSFORM_3D ComponentLocalToBoardTransform( const MB_COMPONENT_3D& aComp, double aBoardThick )
{
    MB_TRANSFORM_3D xf;
    const bool      bot = ( aComp.side == "bottom" );
    xf.translation_mm = { aComp.x_mm + aComp.model_offset_mm[0],
                          -aComp.y_mm + aComp.model_offset_mm[1],
                          ( bot ? 0.0 : aBoardThick ) + aComp.model_offset_mm[2] };
    xf.rotation_deg = { ( bot ? 180.0 : 0.0 ) + aComp.model_rotate_deg[0],
                        aComp.model_rotate_deg[1], aComp.rot_deg + aComp.model_rotate_deg[2] };
    return xf;
}

void AppendBoxTriangles( std::vector<TRI_3D>& aOut, const V3& aMin, const V3& aMax,
                         const MB_TRANSFORM_3D& aXform, unsigned char aR, unsigned char aG,
                         unsigned char aB )
{
    std::array<V3, 8> v;
    for( int m = 0; m < 8; ++m )
    {
        V3 local{ ( m & 1 ) ? aMax[0] : aMin[0], ( m & 2 ) ? aMax[1] : aMin[1],
                  ( m & 4 ) ? aMax[2] : aMin[2] };
        v[m] = TransformPoint( local, aXform );
    }
    static const int q[6][4] = { { 4, 5, 7, 6 }, { 0, 2, 3, 1 }, { 0, 1, 5, 4 },
                                 { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    for( int f = 0; f < 6; ++f )
    {
        const V3& a = v[q[f][0]];
        const V3& b = v[q[f][1]];
        const V3& c = v[q[f][2]];
        const V3& d = v[q[f][3]];
        const V3  n = Normalize( Cross( Sub( b, a ), Sub( c, a ) ) );
        aOut.push_back( { a, b, c, n, aR, aG, aB } );
        aOut.push_back( { a, c, d, n, aR, aG, aB } );
    }
}

// Real Part-Level OCCT Solid Collision Check (using loaded OCCT STEP solids + PCB substrates,
// explicitly excluding intentionally mated connector pairs as MATED!)
std::vector<MB_COLLISION_INFO> RunPartLevelOcctCollisions(
        const MB_ASSEMBLY& aAssembly, const std::map<std::string, MB_PCB_GEOMETRY>& aGeoms )
{
    struct OCCT_PART
    {
        std::string  instance_id;
        std::string  component_ref;
        bool         is_connector = false;
        TopoDS_Shape world_shape;
        Bnd_Box      bbox;
    };

    std::set<std::pair<std::string, std::string>> matedPairs;
    for( const auto& m : aAssembly.mates )
    {
        const std::string a = m.from_instance + ":" + m.from_connector;
        const std::string b = m.to_instance + ":" + m.to_connector;
        matedPairs.insert( { a, b } );
        matedPairs.insert( { b, a } );
    }

    std::vector<OCCT_PART> parts;
    for( const auto& inst : aAssembly.instances )
    {
        auto it = aGeoms.find( inst.id );
        if( it == aGeoms.end() || !it->second.valid )
            continue;
        const auto&   g = it->second;
        const gp_Trsf boardTrsf = MakeOcctTrsf( inst.transform );

        // 1. Real PCB substrate solid in KiCad STEP [0, +thickness] Z-frame
        TopoDS_Shape boardBox = BRepPrimAPI_MakeBox( gp_Pnt( g.min_x_mm, -g.max_y_mm, 0.0 ),
                                                     gp_Pnt( g.max_x_mm, -g.min_y_mm, g.thickness_mm ) )
                                        .Shape();
        TopoDS_Shape wBoard = BRepBuilderAPI_Transform( boardBox, boardTrsf, true ).Shape();
        Bnd_Box      bb;
        BRepBndLib::Add( wBoard, bb );
        parts.push_back( { inst.id, "BOARD", false, wBoard, bb } );

        // 2. Real OCCT STEP component solids (fallback to box only if no STEP model attached)
        for( const auto& comp : g.components )
        {
            const auto&   mdl = LoadOrGetStepModel( comp.model_path );
            const gp_Trsf compTrsf =
                    boardTrsf * MakeOcctTrsf( ComponentLocalToBoardTransform( comp, g.thickness_mm ) );
            TopoDS_Shape wComp;
            if( mdl.valid && !mdl.shape.IsNull() )
            {
                wComp = BRepBuilderAPI_Transform( mdl.shape, compTrsf, true ).Shape();
            }
            else
            {
                const double hw = comp.width_mm * 0.5, hd = comp.depth_mm * 0.5;
                TopoDS_Shape fallback =
                        BRepPrimAPI_MakeBox( gp_Pnt( -hw, -hd, 0.0 ), gp_Pnt( hw, hd, comp.height_mm ) )
                                .Shape();
                wComp = BRepBuilderAPI_Transform( fallback, compTrsf, true ).Shape();
            }
            Bnd_Box cbb;
            BRepBndLib::Add( wComp, cbb );
            parts.push_back( { inst.id, comp.reference, comp.is_connector, wComp, cbb } );
        }
    }

    std::vector<MB_COLLISION_INFO> cols;
    for( size_t i = 0; i < parts.size(); ++i )
    {
        for( size_t j = i + 1; j < parts.size(); ++j )
        {
            if( parts[i].instance_id == parts[j].instance_id )
                continue;

            // Skip intentionally mated connector-to-connector pair
            if( parts[i].is_connector && parts[j].is_connector )
            {
                if( matedPairs.count( { parts[i].instance_id + ":" + parts[i].component_ref,
                                        parts[j].instance_id + ":" + parts[j].component_ref } ) )
                {
                    continue;
                }
            }

            // Fast OCCT bounding-box broad phase
            if( parts[i].bbox.IsOut( parts[j].bbox ) )
                continue;

            // Exact OCCT BRepExtrema solid distance
            BRepExtrema_DistShapeShape dist( parts[i].world_shape, parts[j].world_shape );
            if( !dist.IsDone() )
                continue;
            const double d = dist.Value();
            if( d <= 0.02 ) // Solid contact / penetration
            {
                double x0a, y0a, z0a, x1a, y1a, z1a;
                double x0b, y0b, z0b, x1b, y1b, z1b;
                parts[i].bbox.Get( x0a, y0a, z0a, x1a, y1a, z1a );
                parts[j].bbox.Get( x0b, y0b, z0b, x1b, y1b, z1b );
                V3 ovMin{ std::max( x0a, x0b ), std::max( y0a, y0b ), std::max( z0a, z0b ) };
                V3 ovMax{ std::min( x1a, x1b ), std::min( y1a, y1b ), std::min( z1a, z1b ) };
                const double pen = std::min( { ovMax[0] - ovMin[0], ovMax[1] - ovMin[1],
                                               ovMax[2] - ovMin[2] } );
                if( pen > 0.05 ) // Genuine solid overlap (not coplanar touch)
                {
                    MB_COLLISION_INFO info;
                    info.first_instance = parts[i].instance_id;
                    info.first_component = parts[i].component_ref;
                    info.second_instance = parts[j].instance_id;
                    info.second_component = parts[j].component_ref;
                    info.clearance_mm = -pen;
                    info.overlap_min = ovMin;
                    info.overlap_max = ovMax;
                    cols.push_back( std::move( info ) );
                }
            }
        }
    }

    return cols;
}

} // namespace

// ============================================================================
// Interactive Z-Buffered Real-STEP 3D Multi-Board Viewport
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
    V3 WorldToCam( const V3& aPt, const V3& aCenter ) const
    {
        V3           p = Sub( aPt, aCenter );
        const double yaw = m_yawDeg * DEG2RAD;
        const double pitch = m_pitchDeg * DEG2RAD;
        const double cy = std::cos( yaw ), sy = std::sin( yaw );
        const double cp = std::cos( pitch ), sp = std::sin( pitch );

        const double x1 = cy * p[0] - sy * p[1];
        const double y1 = sy * p[0] + cy * p[1];
        const double z1 = p[2];

        return { x1, cp * y1 - sp * z1, sp * y1 + cp * z1 };
    }

    V3 ProjectCam( const V3& aCamPt, int aW, int aH, double aScale ) const
    {
        const double fovDist = 380.0;
        const double persp = fovDist / std::max( 40.0, fovDist - aCamPt[1] );
        return { aW * 0.5 + aCamPt[0] * aScale * persp,
                 aH * 0.54 - aCamPt[2] * aScale * persp, aCamPt[1] };
    }

    void RasterizeTriangles( wxImage& aImg, std::vector<float>& aZBuf,
                             const std::vector<TRI_3D>& aTris, const V3& aCenter, double aScale,
                             bool aTranslucentRed ) const
    {
        const int      W = aImg.GetWidth();
        const int      H = aImg.GetHeight();
        unsigned char* rgb = aImg.GetData();

        const V3 light1 = Normalize( { 0.45, -0.55, 0.72 } );
        const V3 light2 = Normalize( { -0.60, 0.35, 0.45 } );

        for( const auto& t : aTris )
        {
            const V3 p0 = ProjectCam( WorldToCam( t.v0, aCenter ), W, H, aScale );
            const V3 p1 = ProjectCam( WorldToCam( t.v1, aCenter ), W, H, aScale );
            const V3 p2 = ProjectCam( WorldToCam( t.v2, aCenter ), W, H, aScale );

            const int minX = std::max( 0, static_cast<int>( std::floor( std::min( { p0[0], p1[0], p2[0] } ) ) ) );
            const int maxX = std::min( W - 1, static_cast<int>( std::ceil( std::max( { p0[0], p1[0], p2[0] } ) ) ) );
            const int minY = std::max( 0, static_cast<int>( std::floor( std::min( { p0[1], p1[1], p2[1] } ) ) ) );
            const int maxY = std::min( H - 1, static_cast<int>( std::ceil( std::max( { p0[1], p1[1], p2[1] } ) ) ) );
            if( minX > maxX || minY > maxY )
                continue;

            const double area = ( p1[0] - p0[0] ) * ( p2[1] - p0[1] )
                                - ( p1[1] - p0[1] ) * ( p2[0] - p0[0] );
            if( std::abs( area ) < 1e-4 )
                continue;
            const double invArea = 1.0 / area;

            const double d1 = std::abs( Dot( t.normal, light1 ) );
            const double d2 = std::abs( Dot( t.normal, light2 ) );
            const double shade = std::clamp( 0.34 + 0.56 * d1 + 0.22 * d2, 0.28, 1.15 );

            const unsigned char cr = static_cast<unsigned char>( std::clamp( t.r * shade, 0.0, 255.0 ) );
            const unsigned char cg = static_cast<unsigned char>( std::clamp( t.g * shade, 0.0, 255.0 ) );
            const unsigned char cb = static_cast<unsigned char>( std::clamp( t.b * shade, 0.0, 255.0 ) );

            for( int y = minY; y <= maxY; ++y )
            {
                const double py = y + 0.5;
                for( int x = minX; x <= maxX; ++x )
                {
                    const double px = x + 0.5;
                    const double w0 = ( ( p1[0] - px ) * ( p2[1] - py )
                                        - ( p1[1] - py ) * ( p2[0] - px ) )
                                      * invArea;
                    const double w1 = ( ( p2[0] - px ) * ( p0[1] - py )
                                        - ( p2[1] - py ) * ( p0[0] - px ) )
                                      * invArea;
                    const double w2 = 1.0 - w0 - w1;
                    if( w0 < -1e-4 || w1 < -1e-4 || w2 < -1e-4 )
                        continue;

                    const float z = static_cast<float>( w0 * p0[2] + w1 * p1[2] + w2 * p2[2] );
                    const size_t idx = static_cast<size_t>( y ) * W + x;
                    if( aTranslucentRed )
                    {
                        if( z >= aZBuf[idx] - 2.5f )
                        {
                            rgb[idx * 3 + 0] = static_cast<unsigned char>(
                                    std::min( 255.0, rgb[idx * 3 + 0] * 0.35 + 239.0 * 0.65 ) );
                            rgb[idx * 3 + 1] = static_cast<unsigned char>( rgb[idx * 3 + 1] * 0.35
                                                                           + 55.0 * 0.65 );
                            rgb[idx * 3 + 2] = static_cast<unsigned char>( rgb[idx * 3 + 2] * 0.35
                                                                           + 55.0 * 0.65 );
                        }
                    }
                    else if( z > aZBuf[idx] )
                    {
                        aZBuf[idx] = z;
                        rgb[idx * 3 + 0] = cr;
                        rgb[idx * 3 + 1] = cg;
                        rgb[idx * 3 + 2] = cb;
                    }
                }
            }
        }
    }

    void OnPaint( wxPaintEvent& )
    {
        wxAutoBufferedPaintDC dc( this );
        const wxSize          sz = GetClientSize();
        if( sz.x < 10 || sz.y < 10 )
            return;

        wxImage img( sz.x, sz.y, false );
        unsigned char* rgb = img.GetData();
        // Studio dark gradient background
        for( int y = 0; y < sz.y; ++y )
        {
            const double t = static_cast<double>( y ) / std::max( 1, sz.y - 1 );
            const unsigned char br = static_cast<unsigned char>( 22 + t * 24 );
            const unsigned char bg = static_cast<unsigned char>( 30 + t * 28 );
            const unsigned char bb = static_cast<unsigned char>( 44 + t * 34 );
            for( int x = 0; x < sz.x; ++x )
            {
                const size_t i = ( static_cast<size_t>( y ) * sz.x + x ) * 3;
                rgb[i] = br;
                rgb[i + 1] = bg;
                rgb[i + 2] = bb;
            }
        }

        const auto& asmb = m_owner->Assembly();
        const auto& geoms = m_owner->Geometries();

        // Compute world bounds for framing
        V3   wMin{ 1e9, 1e9, 1e9 }, wMax{ -1e9, -1e9, -1e9 };
        bool hasAny = false;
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
                       ( mask & 4 ) ? ( g.thickness_mm + 9.0 ) : -2.0 };
                V3 wp = TransformPoint( pt, inst.transform );
                for( int k = 0; k < 3; ++k )
                {
                    wMin[k] = std::min( wMin[k], wp[k] );
                    wMax[k] = std::max( wMax[k], wp[k] );
                }
                hasAny = true;
            }
        }

        V3     center{ 65.0, -26.0, 6.0 };
        double span = 120.0;
        if( hasAny )
        {
            center = { ( wMin[0] + wMax[0] ) * 0.5, ( wMin[1] + wMax[1] ) * 0.5,
                       ( wMin[2] + wMax[2] ) * 0.5 };
            span = std::max( { 45.0, wMax[0] - wMin[0], wMax[1] - wMin[1],
                               ( wMax[2] - wMin[2] ) * 1.5 } );
        }
        const double scale = ( std::min( sz.x, sz.y ) * 0.88 / span ) * m_zoom;

        // Build set of colliding part keys ("inst:ref") so colliding 3D STEP bodies glow red
        std::set<std::string> collidingParts;
        for( const auto& col : m_owner->Collisions() )
        {
            collidingParts.insert( col.first_instance + ":" + col.first_component );
            collidingParts.insert( col.second_instance + ":" + col.second_component );
        }

        // Collect all real OCCT STEP triangles + PCB substrate triangles
        static const std::array<unsigned char, 3> boardPalette[] = {
            { 24, 122, 68 },  // Classic KiCad emerald green
            { 28, 92, 174 },  // Mezzanine royal blue
            { 16, 120, 148 }, // IO board teal
            { 109, 44, 212 }  // Purple
        };

        std::vector<TRI_3D> sceneTris;
        size_t              stepModelCount = 0;

        for( size_t i = 0; i < asmb.instances.size(); ++i )
        {
            const auto& inst = asmb.instances[i];
            auto        it = geoms.find( inst.id );
            if( it == geoms.end() || !it->second.valid )
                continue;
            const auto& g = it->second;
            const auto& bc = boardPalette[i % 4];

            // PCB substrate solid
            AppendBoxTriangles( sceneTris, { g.min_x_mm, -g.max_y_mm, 0.0 },
                                { g.max_x_mm, -g.min_y_mm, g.thickness_mm }, inst.transform, bc[0],
                                bc[1], bc[2] );

            // Real OCCT STEP models for every component!
            for( const auto& comp : g.components )
            {
                const bool isColliding =
                        ( collidingParts.count( inst.id + ":" + comp.reference ) > 0 );
                const auto&           mdl = LoadOrGetStepModel( comp.model_path );
                const MB_TRANSFORM_3D compLocalXf =
                        ComponentLocalToBoardTransform( comp, g.thickness_mm );
                if( mdl.valid )
                {
                    ++stepModelCount;
                    for( const auto& st : mdl.triangles )
                    {
                        V3 a = TransformPoint( TransformPoint( st.v0, compLocalXf ), inst.transform );
                        V3 b = TransformPoint( TransformPoint( st.v1, compLocalXf ), inst.transform );
                        V3 c = TransformPoint( TransformPoint( st.v2, compLocalXf ), inst.transform );
                        V3 n = Normalize( Cross( Sub( b, a ), Sub( c, a ) ) );
                        const unsigned char tr = isColliding ? 239 : st.r;
                        const unsigned char tg = isColliding ? 52 : st.g;
                        const unsigned char tb = isColliding ? 52 : st.b;
                        sceneTris.push_back( { a, b, c, n, tr, tg, tb } );
                    }
                }
                else
                {
                    const double hw = comp.width_mm * 0.5, hd = comp.depth_mm * 0.5;
                    const double z0 = ( comp.side == "bottom" ) ? -comp.height_mm : g.thickness_mm;
                    const double z1 = ( comp.side == "bottom" ) ? 0.0 : ( g.thickness_mm + comp.height_mm );
                    AppendBoxTriangles( sceneTris, { comp.x_mm - hw, -comp.y_mm - hd, z0 },
                                        { comp.x_mm + hw, -comp.y_mm + hd, z1 }, inst.transform,
                                        isColliding ? 239 : 48, isColliding ? 52 : 55,
                                        isColliding ? 52 : 68 );
                }
            }
        }

        // Rasterize scene into float Z-buffer
        std::vector<float> zbuf( static_cast<size_t>( sz.x ) * sz.y,
                                 -std::numeric_limits<float>::infinity() );
        RasterizeTriangles( img, zbuf, sceneTris, center, scale, false );

        // Rasterize translucent red 3D collision volumes on top
        if( !m_owner->Collisions().empty() )
        {
            std::vector<TRI_3D> colTris;
            MB_TRANSFORM_3D     identity;
            for( const auto& col : m_owner->Collisions() )
            {
                V3 mn = col.overlap_min;
                V3 mx = col.overlap_max;
                for( int k = 0; k < 3; ++k )
                {
                    if( mx[k] - mn[k] < 1.5 )
                    {
                        double mid = ( mn[k] + mx[k] ) * 0.5;
                        mn[k] = mid - 0.75;
                        mx[k] = mid + 0.75;
                    }
                }
                AppendBoxTriangles( colTris, mn, mx, identity, 239, 68, 68 );
            }
            RasterizeTriangles( img, zbuf, colTris, center, scale, true );
        }

        dc.DrawBitmap( wxBitmap( img ), 0, 0, false );

        // Vector overlay: floor grid edges, board labels, collision summary callout, HUD
        std::unique_ptr<wxGraphicsContext> gc( wxGraphicsContext::Create( dc ) );
        if( !gc )
            return;

        wxFont lblFont( 9, wxFONTFAMILY_SWISS, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_BOLD );
        wxFont subFont( 8, wxFONTFAMILY_TELETYPE, wxFONTSTYLE_NORMAL, wxFONTWEIGHT_NORMAL );

        for( size_t i = 0; i < asmb.instances.size(); ++i )
        {
            const auto& inst = asmb.instances[i];
            auto        it = geoms.find( inst.id );
            if( it == geoms.end() || !it->second.valid )
                continue;
            const auto& g = it->second;
            const auto& bc = boardPalette[i % 4];
            V3 anchorPt = TransformPoint( { g.min_x_mm + 4.0, -g.max_y_mm + 3.0, g.thickness_mm + 1.0 },
                                          inst.transform );
            auto sp = ProjectCam( WorldToCam( anchorPt, center ), sz.x, sz.y, scale );

            wxString txt = wxString::FromUTF8( inst.id );
            if( inst.fixed )
                txt += " [FIXED]";
            double tw = 0, th = 0;
            gc->SetFont( lblFont, *wxWHITE );
            gc->GetTextExtent( txt, &tw, &th );
            gc->SetBrush( wxBrush( wxColour( 15, 23, 42, 210 ) ) );
            gc->SetPen( wxPen( wxColour( bc[0], bc[1], bc[2] ), 1.6 ) );
            gc->DrawRoundedRectangle( sp[0] - 4, sp[1] + 4, tw + 10, th + 6, 4 );
            gc->DrawText( txt, sp[0] + 1, sp[1] + 7 );
        }

        if( !m_owner->Collisions().empty() )
        {
            // Localized red target rings at each overlapping 3D collision region
            for( const auto& col : m_owner->Collisions() )
            {
                V3 mid{ ( col.overlap_min[0] + col.overlap_max[0] ) * 0.5,
                        ( col.overlap_min[1] + col.overlap_max[1] ) * 0.5,
                        ( col.overlap_min[2] + col.overlap_max[2] ) * 0.5 };
                auto sp = ProjectCam( WorldToCam( mid, center ), sz.x, sz.y, scale );
                gc->SetBrush( wxBrush( wxColour( 239, 68, 68, 55 ) ) );
                gc->SetPen( wxPen( wxColour( 252, 165, 165 ), 2.0 ) );
                gc->DrawEllipse( sp[0] - 16, sp[1] - 16, 32, 32 );
            }

            // Dock collision summary banner at top-center so it never covers any board label
            const auto& worst = *std::min_element(
                    m_owner->Collisions().begin(), m_owner->Collisions().end(),
                    []( const MB_COLLISION_INFO& a, const MB_COLLISION_INFO& b )
                    { return a.clearance_mm < b.clearance_mm; } );
            wxString ctxt = wxString::Format( "! %zu OCCT COLLISIONS (max %.2f mm: %s:%s <-> %s:%s)",
                                              m_owner->Collisions().size(), worst.clearance_mm,
                                              wxString::FromUTF8( worst.first_instance ),
                                              wxString::FromUTF8( worst.first_component ),
                                              wxString::FromUTF8( worst.second_instance ),
                                              wxString::FromUTF8( worst.second_component ) );
            double tw = 0, th = 0;
            gc->SetFont( lblFont, *wxWHITE );
            gc->GetTextExtent( ctxt, &tw, &th );
            const double cx = std::max( 16.0, ( sz.x - tw ) * 0.5 );
            const double cy = 14.0;
            gc->SetBrush( wxBrush( wxColour( 220, 38, 38, 240 ) ) );
            gc->SetPen( wxPen( wxColour( 254, 202, 202 ), 1.5 ) );
            gc->DrawRoundedRectangle( cx - 8, cy - 2, tw + 16, th + 8, 4 );
            gc->DrawText( ctxt, cx, cy + 2 );
        }

        gc->SetFont( subFont, wxColour( 203, 213, 225 ) );
        gc->DrawText( wxString::Format(
                              "OCCT STEP 3D Assembly Viewport (Z-Buffered, %zu STEP models, %zu tris)  |  Yaw %.0f  Pitch %.0f  Zoom %.2fx",
                              stepModelCount, sceneTris.size(), m_yawDeg, m_pitchDeg, m_zoom ),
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
    double        m_yawDeg = -34.0;
    double        m_pitchDeg = -28.0;
    double        m_zoom = 1.16;
    bool          m_dragging = false;
    wxPoint       m_lastPos;
};

// ============================================================================
// MB_ASM_FRAME
// ============================================================================

MB_ASM_FRAME::MB_ASM_FRAME( wxWindow* aParent, const std::filesystem::path& aFilePath ) :
        wxFrame( aParent, wxID_ANY, _( "KiCad Multi-Board 3D Assembly Workspace" ),
                 wxDefaultPosition, wxSize( 1400, 850 ) )
{
    // Native KiCad-style menu bar
    auto* menuBar = new wxMenuBar();
    auto* fileMenu = new wxMenu();
    fileMenu->Append( wxID_OPEN, _( "&Open .kicad_mbasm...\tCtrl+O" ) );
    fileMenu->Append( wxID_SAVE, _( "&Save\tCtrl+S" ) );
    fileMenu->AppendSeparator();
    fileMenu->Append( wxID_EXIT, _( "&Close\tCtrl+W" ) );
    auto* asmMenu = new wxMenu();
    asmMenu->Append( wxID_HIGHEST + 201, _( "Check OCCT 3D &Collisions" ) );
    asmMenu->Append( wxID_HIGHEST + 202, _( "Export Unified &STEP..." ) );
    menuBar->Append( fileMenu, _( "&File" ) );
    menuBar->Append( asmMenu, _( "&Assembly" ) );
    SetMenuBar( menuBar );

    Bind( wxEVT_MENU, &MB_ASM_FRAME::OnOpen, this, wxID_OPEN );
    Bind( wxEVT_MENU, &MB_ASM_FRAME::OnSave, this, wxID_SAVE );
    Bind( wxEVT_MENU, [this]( wxCommandEvent& ) { Close(); }, wxID_EXIT );
    Bind( wxEVT_MENU, &MB_ASM_FRAME::OnCheckCollisions, this, wxID_HIGHEST + 201 );
    Bind( wxEVT_MENU, &MB_ASM_FRAME::OnExportStep, this, wxID_HIGHEST + 202 );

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
    addBtn( _( "Check OCCT Collisions" ), &MB_ASM_FRAME::OnCheckCollisions );
    addBtn( _( "Export Unified STEP..." ), &MB_ASM_FRAME::OnExportStep );

    barSizer->AddStretchSpacer( 1 );

    auto addCamBtn = [&]( const wxString& label, double yaw, double pitch )
    {
        auto* b = new wxButton( bar, wxID_ANY, label );
        b->Bind( wxEVT_BUTTON, [this, yaw, pitch]( wxCommandEvent& ) { OnCameraPreset( yaw, pitch ); } );
        barSizer->Add( b, 0, wxALL | wxALIGN_CENTER_VERTICAL, 3 );
    };
    addCamBtn( _( "Iso" ), -34.0, -28.0 );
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

    // 1. Board Instances & 3D Transform (sized cleanly so all 3 rows & columns fit without truncation)
    auto* instBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel, _( "Board Instances & 3D Transform" ) );
    m_instList = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxSize( -1, 118 ),
                                 wxLC_REPORT | wxLC_SINGLE_SEL );
    m_instList->InsertColumn( 0, _( "Instance" ), wxLIST_FORMAT_LEFT, 138 );
    m_instList->InsertColumn( 1, _( "Anchor" ), wxLIST_FORMAT_LEFT, 60 );
    m_instList->InsertColumn( 2, _( "Translation (mm)" ), wxLIST_FORMAT_LEFT, 132 );
    m_instList->InsertColumn( 3, _( "Rotation (deg)" ), wxLIST_FORMAT_LEFT, 110 );
    instBox->Add( m_instList, 0, wxEXPAND | wxALL, 4 );

    auto* xfGrid = new wxFlexGridSizer( 2, 6, 4, 4 );
    auto  makeSpin = [&]( double mn, double mx, double inc )
    {
        auto* s = new wxSpinCtrlDouble( rightPanel, wxID_ANY );
        s->SetRange( mn, mx );
        s->SetIncrement( inc );
        s->SetDigits( 2 );
        s->SetMinSize( wxSize( 78, -1 ) );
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
    m_mateList->InsertColumn( 0, _( "Mate" ), wxLIST_FORMAT_LEFT, 112 );
    m_mateList->InsertColumn( 1, _( "From" ), wxLIST_FORMAT_LEFT, 112 );
    m_mateList->InsertColumn( 2, _( "To" ), wxLIST_FORMAT_LEFT, 145 );
    m_mateList->InsertColumn( 3, _( "Standoff" ), wxLIST_FORMAT_RIGHT, 78 );
    mateBox->Add( m_mateList, 0, wxEXPAND | wxALL, 4 );

    auto* mateGrid = new wxFlexGridSizer( 2, 4, 4, 6 );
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

    // 3. Real OCCT 3D Collision / Interference Detection
    auto* colBox = new wxStaticBoxSizer( wxVERTICAL, rightPanel,
                                         _( "OCCT 3D Collision / Interference Detection" ) );
    m_collisionBanner = new wxStaticText( rightPanel, wxID_ANY, _( "0 collisions detected" ) );
    wxFont bf = m_collisionBanner->GetFont();
    bf.SetWeight( wxFONTWEIGHT_BOLD );
    m_collisionBanner->SetFont( bf );
    colBox->Add( m_collisionBanner, 0, wxALL, 4 );

    m_collisionList = new wxListCtrl( rightPanel, wxID_ANY, wxDefaultPosition, wxDefaultSize,
                                      wxLC_REPORT | wxLC_SINGLE_SEL );
    m_collisionList->InsertColumn( 0, _( "Board A / Part" ), wxLIST_FORMAT_LEFT, 162 );
    m_collisionList->InsertColumn( 1, _( "Board B / Part" ), wxLIST_FORMAT_LEFT, 185 );
    m_collisionList->InsertColumn( 2, _( "Overlap" ), wxLIST_FORMAT_RIGHT, 92 );
    colBox->Add( m_collisionList, 1, wxEXPAND | wxALL, 4 );
    rightSizer->Add( colBox, 1, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, 6 );

    rightPanel->SetSizer( rightSizer );

    split->SplitVertically( m_viewport, rightPanel, 905 );
    split->SetMinimumPaneSize( 475 );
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
    m_collisions = RunPartLevelOcctCollisions( m_assembly, m_geometries );
    PopulateLists();
    LoadSelectedInstanceControls();
    LoadSelectedMateControls();

    if( m_collisions.empty() )
    {
        m_collisionBanner->SetLabel( _( "PASS: 0 OCCT 3D collisions (mated connectors engaged)" ) );
        m_collisionBanner->SetForegroundColour( wxColour( 74, 222, 128 ) );
    }
    else
    {
        m_collisionBanner->SetLabel( wxString::Format(
                _( "INTERFERENCE: %zu OCCT 3D collision(s) detected!" ), m_collisions.size() ) );
        m_collisionBanner->SetForegroundColour( wxColour( 248, 113, 113 ) );
    }

    SetStatusText( wxString::Format( _( "Boards: %zu  |  Mates: %zu  |  OCCT Collisions: %zu" ),
                                     m_assembly.instances.size(), m_assembly.mates.size(),
                                     m_collisions.size() ),
                   0 );
    if( !errors.empty() )
        SetStatusText( wxString::FromUTF8( errors.front() ), 1 );
    else
        SetStatusText( _( "Connector mates & OCCT solids resolved" ), 1 );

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

    if( m_selectedInst >= 0 && m_selectedInst < m_instList->GetItemCount() )
    {
        m_instList->SetItemState( m_selectedInst, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                  wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED );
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

    if( m_selectedMate >= 0 && m_selectedMate < m_mateList->GetItemCount() )
    {
        m_mateList->SetItemState( m_selectedMate, wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED,
                                  wxLIST_STATE_SELECTED | wxLIST_STATE_FOCUSED );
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
    m_collisions = RunPartLevelOcctCollisions( m_assembly, m_geometries );
    PopulateLists();

    if( m_collisions.empty() )
    {
        m_collisionBanner->SetLabel( _( "PASS: 0 OCCT 3D collisions (mated connectors engaged)" ) );
        m_collisionBanner->SetForegroundColour( wxColour( 74, 222, 128 ) );
    }
    else
    {
        m_collisionBanner->SetLabel( wxString::Format(
                _( "INTERFERENCE: %zu OCCT 3D collision(s) detected!" ), m_collisions.size() ) );
        m_collisionBanner->SetForegroundColour( wxColour( 248, 113, 113 ) );
    }

    SetStatusText( wxString::Format( _( "Boards: %zu  |  Mates: %zu  |  OCCT Collisions: %zu" ),
                                     m_assembly.instances.size(), m_assembly.mates.size(),
                                     m_collisions.size() ),
                   0 );
    SetStatusText( wxString::Format( _( "Updated transform for %s" ), wxString::FromUTF8( inst.id ) ), 1 );

    if( m_viewport )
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

void MB_ASM_FRAME::OnCheckCollisions( wxCommandEvent& ) { ResolveAndRefresh(); }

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
