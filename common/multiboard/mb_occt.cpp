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

#include <multiboard/mb_occt.h>
#include <algorithm>
#include <set>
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

namespace MULTIBOARD
{
// Global session cache of loaded & tessellated OCCT STEP models
static std::map<std::string, STEP_MODEL_CACHE_ENTRY>& GetStepModelCache()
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

static gp_Trsf MakeOcctTrsf( const MB_TRANSFORM_3D& aXf )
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

} // namespace MULTIBOARD
