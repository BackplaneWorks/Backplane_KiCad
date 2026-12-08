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

#include "multiboard_assembly.h"
#include "multiboard_board.h"

#include <assembly/assembly_exporter.h>
#include <board.h>
#include <exporters/step/exporter_step.h>
#include <project.h>
#include <reporter.h>
#include <wx/utils.h>

#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepGProp.hxx>
#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <Poly_Triangulation.hxx>
#include <Quantity_Color.hxx>
#include <STEPCAFControl_Reader.hxx>
#include <TDF_ChildIterator.hxx>
#include <TDF_LabelSequence.hxx>
#include <TDataStd_Name.hxx>
#include <TDocStd_Document.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <XCAFDoc_DocumentTool.hxx>
#include <XCAFDoc_ShapeTool.hxx>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Dir.hxx>
#include <gp_Pnt.hxx>
#include <gp_Vec.hxx>

#include <wx/string.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <set>
#include <unordered_map>


namespace
{
constexpr double MB_DEG2RAD = M_PI / 180.0;


gp_Trsf rotation( const gp_Dir& aAxis, double aDegrees )
{
    gp_Trsf t;
    t.SetRotation( gp_Ax1( gp_Pnt( 0, 0, 0 ), aAxis ), aDegrees * MB_DEG2RAD );
    return t;
}


gp_Trsf translation( double aX, double aY, double aZ )
{
    gp_Trsf t;
    t.SetTranslation( gp_Vec( aX, aY, aZ ) );
    return t;
}
} // namespace


const MB_RESOLVED_BOARD* MB_RESOLVED_ASSEMBLY::Find( const std::string& aModule ) const
{
    for( const MB_RESOLVED_BOARD& b : boards )
    {
        if( b.module == aModule )
            return &b;
    }

    return nullptr;
}


gp_Trsf MbEntryFrame( const MB_ENTRY& aEntry, double aBoardThicknessMm )
{
    // KiCad's STEP exporter maps board (x, y) to (x, -y) with the board's bottom face at Z=0 and
    // its top face at Z=thickness.  A footprint rotation is counter-clockwise in both frames.
    const double z = aEntry.bottom ? 0.0 : aBoardThicknessMm;
    gp_Trsf      frame = translation( aEntry.x_mm, -aEntry.y_mm, z )
                    * rotation( gp::DZ(), aEntry.rotation_deg );

    if( aEntry.bottom )
        frame = frame * rotation( gp::DX(), 180.0 );   // outward normal is -Z

    return frame;
}


gp_Trsf MbMateTransform( const gp_Trsf& aFixedBoard, const MB_ENTRY& aFixedEntry,
                         double aFixedThickness, const MB_ENTRY& aMovingEntry,
                         double aMovingThickness, const MB_MATE& aMate )
{
    // Mating frame, expressed in the fixed connector's frame: shift along the face plane by the
    // offset, out along the normal by the standoff, twist about the normal, and turn the moving
    // connector over so it faces back down onto the fixed one (unless flipped).  The turn-over is
    // about the Y axis: KiCad's mating footprint pairs are drawn as left-right mirror images of
    // each other (PinHeader pin 2 at +X, PinSocket pin 2 at -X), the same convention as its
    // default left-right footprint flip, so this brings pin N onto pin N.
    gp_Trsf mate = translation( aMate.offset_x_mm, aMate.offset_y_mm, aMate.standoff_mm )
                   * rotation( gp::DZ(), aMate.rotate_deg );

    if( !aMate.flip )
        mate = mate * rotation( gp::DY(), 180.0 );

    const gp_Trsf fixedFrame = MbEntryFrame( aFixedEntry, aFixedThickness );
    const gp_Trsf movingFrame = MbEntryFrame( aMovingEntry, aMovingThickness );

    return aFixedBoard * fixedFrame * mate * movingFrame.Inverted();
}


gp_Trsf MbPlacementTransform( const std::array<double, 3>& aTranslation,
                              const std::array<double, 3>& aRotationDeg )
{
    // Same convention as pcbnew/assembly's InstanceTransform: T * Rz * Ry * Rx.
    return translation( aTranslation[0], aTranslation[1], aTranslation[2] )
           * rotation( gp::DZ(), aRotationDeg[2] ) * rotation( gp::DY(), aRotationDeg[1] )
           * rotation( gp::DX(), aRotationDeg[0] );
}


void MbDecomposeTransform( const gp_Trsf& aTransform, std::array<double, 3>& aTranslation,
                           std::array<double, 3>& aRotationDeg )
{
    const gp_XYZ t = aTransform.TranslationPart();
    aTranslation = { t.X(), t.Y(), t.Z() };

    // R = Rz(c) * Ry(b) * Rx(a)
    const gp_Mat m = aTransform.VectorialPart();
    const double r20 = std::clamp( m.Value( 3, 1 ), -1.0, 1.0 );
    double       a, b, c;

    b = std::asin( -r20 );

    if( std::abs( r20 ) < 1.0 - 1e-9 )
    {
        a = std::atan2( m.Value( 3, 2 ), m.Value( 3, 3 ) );
        c = std::atan2( m.Value( 2, 1 ), m.Value( 1, 1 ) );
    }
    else
    {
        // Gimbal lock: fold the X rotation into Z.
        a = 0.0;
        c = std::atan2( -m.Value( 1, 2 ), m.Value( 2, 2 ) );
    }

    aRotationDeg = { a / MB_DEG2RAD, b / MB_DEG2RAD, c / MB_DEG2RAD };

    for( double& v : aRotationDeg )
    {
        if( std::abs( v ) < 1e-9 )
            v = 0.0;
    }
}


MB_RESOLVED_ASSEMBLY MbResolveAssembly( const MB_ASSEMBLY& aAssembly, const MB_SYSTEM& aSystem,
                                        const MB_LIVE& aLive )
{
    MB_RESOLVED_ASSEMBLY result;
    std::map<std::string, gp_Trsf> solved;

    auto liveEntry = [&]( const std::string& aModule, const std::string& aRef ) -> const MB_ENTRY*
    {
        // Geometry follows the live board; the snapshot is only a fallback.
        auto it = aLive.find( aModule );

        if( it != aLive.end() )
        {
            for( const MB_ENTRY& e : it->second.entries )
            {
                if( e.ref == aRef )
                    return &e;
            }
        }

        return aSystem.FindEntry( aModule, aRef );
    };

    auto thickness = [&]( const std::string& aModule )
    {
        auto it = aLive.find( aModule );
        return it != aLive.end() && it->second.loaded ? it->second.thickness_mm : 1.6;
    };

    // Every module of the system takes part; ones without a placement sit at the origin.
    std::vector<std::string> order;

    for( const MB_MODULE& module : aSystem.modules )
        order.push_back( module.name );

    for( const MB_MATE& mate : aAssembly.mates )
    {
        for( const std::string& name : { mate.fixed_module, mate.moving_module } )
        {
            if( !aSystem.FindModule( name ) )
                result.errors.push_back( "Mate references unknown board module " + name );
        }
    }

    std::function<bool( const std::string&, std::set<std::string>& )> solve =
            [&]( const std::string& aModule, std::set<std::string>& aActive ) -> bool
    {
        if( solved.count( aModule ) )
            return true;

        if( !aActive.insert( aModule ).second )
        {
            result.errors.push_back( "Mate cycle through board module " + aModule );
            return false;
        }

        const MB_MATE* mate = aAssembly.MateForMoving( aModule );
        bool           ok = true;

        if( mate && aSystem.FindModule( mate->fixed_module ) )
        {
            const MB_ENTRY* fixedEntry = liveEntry( mate->fixed_module, mate->fixed_entry );
            const MB_ENTRY* movingEntry = liveEntry( mate->moving_module, mate->moving_entry );

            if( !fixedEntry || !movingEntry )
            {
                result.errors.push_back( "Mate " + mate->fixed_module + " " + mate->fixed_entry
                                         + " / " + mate->moving_module + " " + mate->moving_entry
                                         + " references a connector that does not exist" );
                ok = false;
            }
            else if( solve( mate->fixed_module, aActive ) )
            {
                solved[aModule] = MbMateTransform( solved[mate->fixed_module], *fixedEntry,
                                                   thickness( mate->fixed_module ), *movingEntry,
                                                   thickness( aModule ), *mate );
            }
            else
            {
                ok = false;
            }
        }

        if( !solved.count( aModule ) )
        {
            const MB_PLACEMENT* p = aAssembly.FindPlacement( aModule );
            solved[aModule] = p ? MbPlacementTransform( p->translation, p->rotation ) : gp_Trsf();
        }

        aActive.erase( aModule );
        return ok;
    };

    for( const std::string& name : order )
    {
        std::set<std::string> active;
        solve( name, active );

        MB_RESOLVED_BOARD board;
        board.module = name;
        board.pcb = aSystem.FindModule( name )->PcbPath( aSystem.base_directory );
        board.transform = solved[name];
        board.thickness_mm = thickness( name );
        board.mate = aAssembly.MateForMoving( name );

        if( const MB_PLACEMENT* p = aAssembly.FindPlacement( name ) )
            board.visible = p->visible;

        result.boards.push_back( board );
    }

    return result;
}


namespace
{
const MB_ENTRY* liveEntryOf( const MB_LIVE& aLive, const std::string& aModule, const std::string& aRef )
{
    auto it = aLive.find( aModule );

    if( it == aLive.end() )
        return nullptr;

    for( const MB_ENTRY& e : it->second.entries )
    {
        if( e.ref == aRef )
            return &e;
    }

    return nullptr;
}


/// Pin position in assembly coordinates (mating face of its board).
std::optional<gp_XYZ> pinWorld( const MB_PIN& aPin, const MB_ENTRY& aEntry,
                                const MB_RESOLVED_BOARD& aBoard )
{
    if( !aPin.at )
        return std::nullopt;

    gp_XYZ p( ( *aPin.at )[0], -( *aPin.at )[1], aEntry.bottom ? 0.0 : aBoard.thickness_mm );
    aBoard.transform.Transforms( p );
    return p;
}
} // namespace


std::vector<MB_ERC_ITEM> MbCheckMatePins( const MB_RESOLVED_ASSEMBLY& aResolved,
                                          const MB_ASSEMBLY& aAssembly, const MB_SYSTEM& aSystem,
                                          const MB_LIVE& aLive )
{
    constexpr double TOLERANCE = 0.25;   // mm
    std::vector<MB_ERC_ITEM> items;

    for( const MB_MATE& mate : aAssembly.mates )
    {
        const MB_RESOLVED_BOARD* fixedBoard = aResolved.Find( mate.fixed_module );
        const MB_RESOLVED_BOARD* movingBoard = aResolved.Find( mate.moving_module );
        const MB_ENTRY* fixed = liveEntryOf( aLive, mate.fixed_module, mate.fixed_entry );
        const MB_ENTRY* moving = liveEntryOf( aLive, mate.moving_module, mate.moving_entry );

        if( !fixedBoard || !movingBoard || !fixed || !moving )
            continue;

        // Pin map: the system connection between these two connectors, else 1:1.
        std::vector<std::pair<std::string, std::string>> links;   // fixed pin, moving pin
        std::string connection;

        for( const MB_CONNECTION& c : aSystem.connections )
        {
            const MB_ENTRY* from = aSystem.FindEntry( c.from_module, c.from_entry );

            if( c.from_module == mate.fixed_module && c.from_entry == mate.fixed_entry
                && c.to_module == mate.moving_module && c.to_entry == mate.moving_entry )
            {
                for( const MB_PIN_LINK& l : c.EffectivePins( from ) )
                    links.emplace_back( l.from_pin, l.to_pin );

                connection = c.uuid;
            }
            else if( c.to_module == mate.fixed_module && c.to_entry == mate.fixed_entry
                     && c.from_module == mate.moving_module && c.from_entry == mate.moving_entry )
            {
                for( const MB_PIN_LINK& l : c.EffectivePins( from ) )
                    links.emplace_back( l.to_pin, l.from_pin );

                connection = c.uuid;
            }
        }

        if( links.empty() )
        {
            for( const MB_PIN& p : fixed->pins )
                links.emplace_back( p.number, p.number );
        }

        int         aligned = 0, compared = 0;
        std::string firstMiss;

        for( const auto& [fp, mp] : links )
        {
            const MB_PIN* a = fixed->FindPin( fp );
            const MB_PIN* b = moving->FindPin( mp );

            if( !a || !b )
                continue;

            std::optional<gp_XYZ> pa = pinWorld( *a, *fixed, *fixedBoard );
            std::optional<gp_XYZ> pb = pinWorld( *b, *moving, *movingBoard );

            if( !pa || !pb )
                continue;

            compared++;

            if( std::hypot( pa->X() - pb->X(), pa->Y() - pb->Y() ) <= TOLERANCE )
            {
                aligned++;
                continue;
            }

            if( !firstMiss.empty() )
                continue;

            // Which fixed pin does the moving pin actually land on?
            std::string landed;

            for( const MB_PIN& other : fixed->pins )
            {
                std::optional<gp_XYZ> po = pinWorld( other, *fixed, *fixedBoard );

                if( po && std::hypot( po->X() - pb->X(), po->Y() - pb->Y() ) <= TOLERANCE )
                    landed = other.number;
            }

            firstMiss = mate.moving_module + " " + mate.moving_entry + "." + mp + " should meet "
                        + mate.fixed_module + " " + mate.fixed_entry + "." + fp
                        + ( landed.empty() ? std::string( " but lands on no pin" )
                                           : " but lands on pin " + landed );
        }

        if( compared == 0 || aligned == compared )
            continue;

        // Would a different twist about the mating axis line the pins up?
        std::string suggestion;

        for( double twist : { 90.0, 180.0, 270.0 } )
        {
            MB_ASSEMBLY trial = aAssembly;

            for( MB_MATE& m : trial.mates )
            {
                if( m.uuid == mate.uuid )
                    m.rotate_deg = std::fmod( mate.rotate_deg + twist, 360.0 );
            }

            MB_RESOLVED_ASSEMBLY     solved = MbResolveAssembly( trial, aSystem, aLive );
            const MB_RESOLVED_BOARD* fb = solved.Find( mate.fixed_module );
            const MB_RESOLVED_BOARD* mb = solved.Find( mate.moving_module );
            int                      ok = 0;

            for( const auto& [fp, mp] : links )
            {
                const MB_PIN* a = fixed->FindPin( fp );
                const MB_PIN* b = moving->FindPin( mp );

                if( !a || !b )
                    continue;

                std::optional<gp_XYZ> pa = pinWorld( *a, *fixed, *fb );
                std::optional<gp_XYZ> pb = pinWorld( *b, *moving, *mb );

                if( pa && pb && std::hypot( pa->X() - pb->X(), pa->Y() - pb->Y() ) <= TOLERANCE )
                    ok++;
            }

            if( ok == compared )
            {
                char buf[64];
                snprintf( buf, sizeof( buf ), "; rotating the mate to %.0f deg lines every pin up",
                          std::fmod( mate.rotate_deg + twist, 360.0 ) );
                suggestion = buf;
                break;
            }
        }

        MB_ERC_ITEM item;
        item.code = MB_ERC_CODE::REVERSED_PINOUT;
        item.severity = MB_SEVERITY::ERROR;
        item.message = "3D mate " + mate.fixed_module + " " + mate.fixed_entry + " / "
                       + mate.moving_module + " " + mate.moving_entry + ": only "
                       + std::to_string( aligned ) + "/" + std::to_string( compared )
                       + " mapped pins meet (" + firstMiss + ")" + suggestion;
        item.connection = connection;
        item.module = mate.moving_module;
        item.entry = mate.moving_entry;
        items.push_back( item );
    }

    return items;
}


ASSEMBLY_MANIFEST MbToAssemblyManifest( const MB_RESOLVED_ASSEMBLY& aResolved,
                                        const std::string& aName )
{
    ASSEMBLY_MANIFEST manifest;
    manifest.name = aName;

    for( const MB_RESOLVED_BOARD& b : aResolved.boards )
    {
        if( !b.visible )
            continue;

        ASSEMBLY_INSTANCE instance;
        instance.id = b.module;
        instance.kind = "board";
        instance.source = b.pcb.string();
        MbDecomposeTransform( b.transform, instance.transform.translation,
                              instance.transform.rotation );
        manifest.instances.push_back( std::move( instance ) );
    }

    if( !manifest.instances.empty() )
        manifest.anchor = manifest.instances.front().id;

    return manifest;
}


// ---------------------------------------------------------------------------------------------
// Geometry
// ---------------------------------------------------------------------------------------------

bool MbExportBoardStep( const std::filesystem::path& aPcb, const std::filesystem::path& aStep,
                        REPORTER* aReporter )
{
    std::shared_ptr<BOARD> board = MbLoadChildBoard( aPcb );

    EXPORTER_STEP_PARAMS params;
    params.m_Overwrite = true;
    params.m_ExportComponents = true;
    params.m_ExportBoardBody = true;
    params.m_SubstModels = true;
    params.m_IncludeUnspecified = true;
    params.m_OptimizeStep = false;

    // A passively loaded child project does not publish ${KIPRJMOD}; the board editor gets it
    // from the active project.  Point it at the child's folder for the export so footprint 3D
    // models written as ${KIPRJMOD}/... resolve exactly as they do when the child is opened.
    wxString   previous;
    const bool hadPrevious = wxGetEnv( PROJECT_VAR_NAME, &previous );
    wxSetEnv( PROJECT_VAR_NAME, wxString::FromUTF8( std::filesystem::absolute( aPcb ).parent_path().string() ) );

    EXPORTER_STEP exporter( board.get(), params,
                            aReporter ? aReporter : &NULL_REPORTER::GetInstance() );
    exporter.m_outputFile = wxString::FromUTF8( aStep.string() );
    const bool ok = exporter.Export() && std::filesystem::exists( aStep );

    if( hadPrevious )
        wxSetEnv( PROJECT_VAR_NAME, previous );
    else
        wxUnsetEnv( PROJECT_VAR_NAME );

    return ok;
}


size_t MB_BOARD_GEOMETRY::TriangleCount() const
{
    size_t n = 0;

    for( const MB_PART& p : parts )
        n += p.colors.size();

    return n;
}


namespace
{
struct XCAF_CONTEXT
{
    Handle( XCAFDoc_ShapeTool ) shapes;
    Handle( XCAFDoc_ColorTool ) colors;
};


bool labelColor( const XCAF_CONTEXT& aCtx, const TDF_Label& aLabel, Quantity_Color& aColor )
{
    return aCtx.colors->GetColor( aLabel, XCAFDoc_ColorSurf, aColor )
           || aCtx.colors->GetColor( aLabel, XCAFDoc_ColorGen, aColor );
}


std::string labelName( const TDF_Label& aLabel )
{
    Handle( TDataStd_Name ) name;

    if( aLabel.FindAttribute( TDataStd_Name::GetID(), name ) )
    {
        TCollection_AsciiString ascii( name->Get() );
        return ascii.ToCString();
    }

    return {};
}


std::array<uint8_t, 3> toRgb( const Quantity_Color& aColor )
{
    // XCAF colours are linear RGB; convert to sRGB for display.
    double r, g, b;
    aColor.Values( r, g, b, Quantity_TOC_sRGB );
    auto c = []( double v ) { return static_cast<uint8_t>( std::clamp( v, 0.0, 1.0 ) * 255.0 + 0.5 ); };
    return { c( r ), c( g ), c( b ) };
}


void tessellate( MB_PART& aPart, const TopoDS_Shape& aShape,
                 const std::unordered_map<const void*, std::array<uint8_t, 3>>& aFaceColors,
                 std::array<uint8_t, 3> aDefault )
{
    BRepMesh_IncrementalMesh mesher( aShape, 0.05, Standard_False, 0.35, Standard_True );

    for( TopExp_Explorer ex( aShape, TopAbs_FACE ); ex.More(); ex.Next() )
    {
        const TopoDS_Face&         face = TopoDS::Face( ex.Current() );
        TopLoc_Location            loc;
        Handle( Poly_Triangulation ) tri = BRep_Tool::Triangulation( face, loc );

        if( tri.IsNull() || tri->NbTriangles() == 0 )
            continue;

        if( !tri->HasNormals() )
            BRepLib_ToolTriangulatedShape::ComputeNormals( face, tri );

        const gp_Trsf trsf = loc.Transformation();
        const bool    reversed = face.Orientation() == TopAbs_REVERSED;

        std::array<uint8_t, 3> color = aDefault;
        auto it = aFaceColors.find( face.TShape().get() );

        if( it != aFaceColors.end() )
            color = it->second;

        for( int t = 1; t <= tri->NbTriangles(); ++t )
        {
            int n[3];
            tri->Triangle( t ).Get( n[0], n[1], n[2] );

            if( reversed )
                std::swap( n[1], n[2] );

            for( int k = 0; k < 3; ++k )
            {
                gp_Pnt p = tri->Node( n[k] ).Transformed( trsf );
                gp_Dir d = tri->HasNormals() ? tri->Normal( n[k] ) : gp_Dir( 0, 0, 1 );
                gp_Vec v( d );
                v.Transform( trsf );

                if( reversed )
                    v.Reverse();

                if( v.Magnitude() > 1e-12 )
                    v.Normalize();

                MB_MESH_VERTEX vertex;
                vertex.pos[0] = static_cast<float>( p.X() );
                vertex.pos[1] = static_cast<float>( p.Y() );
                vertex.pos[2] = static_cast<float>( p.Z() );
                vertex.normal[0] = static_cast<float>( v.X() );
                vertex.normal[1] = static_cast<float>( v.Y() );
                vertex.normal[2] = static_cast<float>( v.Z() );
                aPart.triangles.push_back( vertex );
            }

            aPart.colors.push_back( color );
        }
    }
}


/**
 * Walk the XCAF label tree.  Every leaf solid is emitted with its accumulated location, its own
 * or inherited colour and the colours of its coloured sub-shapes (faces).
 */
void collectLeaves( const XCAF_CONTEXT& aCtx, const TDF_Label& aLabel, const TopLoc_Location& aLoc,
                    std::optional<Quantity_Color> aInherited,
                    std::vector<std::pair<TopoDS_Shape, std::optional<Quantity_Color>>>& aLeaves,
                    std::unordered_map<const void*, std::array<uint8_t, 3>>& aFaceColors )
{
    Quantity_Color own;

    if( labelColor( aCtx, aLabel, own ) )
        aInherited = own;

    if( XCAFDoc_ShapeTool::IsReference( aLabel ) )
    {
        TDF_Label referred;
        XCAFDoc_ShapeTool::GetReferredShape( aLabel, referred );
        collectLeaves( aCtx, referred, aLoc * XCAFDoc_ShapeTool::GetLocation( aLabel ), aInherited,
                       aLeaves, aFaceColors );
        return;
    }

    if( XCAFDoc_ShapeTool::IsAssembly( aLabel ) )
    {
        TDF_LabelSequence components;
        XCAFDoc_ShapeTool::GetComponents( aLabel, components );

        for( Standard_Integer i = 1; i <= components.Length(); ++i )
            collectLeaves( aCtx, components.Value( i ), aLoc, aInherited, aLeaves, aFaceColors );

        return;
    }

    TopoDS_Shape shape = XCAFDoc_ShapeTool::GetShape( aLabel );

    if( shape.IsNull() )
        return;

    TDF_LabelSequence subShapes;
    XCAFDoc_ShapeTool::GetSubShapes( aLabel, subShapes );

    for( Standard_Integer i = 1; i <= subShapes.Length(); ++i )
    {
        Quantity_Color subColor;

        if( !labelColor( aCtx, subShapes.Value( i ), subColor ) )
            continue;

        TopoDS_Shape sub = XCAFDoc_ShapeTool::GetShape( subShapes.Value( i ) );

        for( TopExp_Explorer ex( sub, TopAbs_FACE ); ex.More(); ex.Next() )
            aFaceColors[ex.Current().TShape().get()] = toRgb( subColor );
    }

    aLeaves.emplace_back( shape.Moved( aLoc ), aInherited );
}
} // namespace


MB_BOARD_GEOMETRY MbLoadBoardGeometry( const std::string& aModule, const std::filesystem::path& aStep )
{
    MB_BOARD_GEOMETRY geometry;
    geometry.module = aModule;

    Handle( TDocStd_Document ) doc = new TDocStd_Document( "MultiboardGeometry" );
    STEPCAFControl_Reader reader;
    reader.SetColorMode( true );
    reader.SetNameMode( true );

    if( reader.ReadFile( aStep.string().c_str() ) != IFSelect_RetDone || !reader.Transfer( doc ) )
        throw std::runtime_error( "cannot read board geometry " + aStep.string() );

    XCAF_CONTEXT ctx{ XCAFDoc_DocumentTool::ShapeTool( doc->Main() ),
                      XCAFDoc_DocumentTool::ColorTool( doc->Main() ) };

    TDF_LabelSequence roots;
    ctx.shapes->GetFreeShapes( roots );

    // The exporter writes one assembly whose components are the board body and one instance per
    // footprint, each named after its reference designator.
    std::vector<std::pair<TDF_Label, TopLoc_Location>> groups;

    for( Standard_Integer r = 1; r <= roots.Length(); ++r )
    {
        if( XCAFDoc_ShapeTool::IsAssembly( roots.Value( r ) ) )
        {
            TDF_LabelSequence components;
            XCAFDoc_ShapeTool::GetComponents( roots.Value( r ), components );

            for( Standard_Integer i = 1; i <= components.Length(); ++i )
                groups.emplace_back( components.Value( i ), TopLoc_Location() );
        }
        else
        {
            groups.emplace_back( roots.Value( r ), TopLoc_Location() );
        }
    }

    for( const auto& [label, loc] : groups )
    {
        std::string name = labelName( label );

        if( XCAFDoc_ShapeTool::IsReference( label ) && name.empty() )
        {
            TDF_Label referred;
            XCAFDoc_ShapeTool::GetReferredShape( label, referred );
            name = labelName( referred );
        }

        std::vector<std::pair<TopoDS_Shape, std::optional<Quantity_Color>>> leaves;
        std::unordered_map<const void*, std::array<uint8_t, 3>>             faceColors;
        collectLeaves( ctx, label, loc, std::nullopt, leaves, faceColors );

        if( leaves.empty() )
            continue;

        MB_PART part;
        part.name = name;

        // The board body is the component whose name carries "PCB" (exporter convention) or the
        // largest flat solid; component instances are named by reference designator.
        const std::string upperName = wxString::FromUTF8( name ).Upper().ToStdString();
        part.board_body = upperName.find( "PCB" ) != std::string::npos
                          || upperName.find( "BOARD" ) != std::string::npos;

        BRep_Builder    builder;
        TopoDS_Compound compound;
        builder.MakeCompound( compound );

        for( const auto& [shape, color] : leaves )
        {
            builder.Add( compound, shape );
            const std::array<uint8_t, 3> fallback =
                    color ? toRgb( *color )
                          : ( part.board_body ? std::array<uint8_t, 3>{ 30, 100, 50 }
                                              : std::array<uint8_t, 3>{ 160, 160, 165 } );
            tessellate( part, shape, faceColors, fallback );
        }

        part.shape = compound;

        Bnd_Box box;
        BRepBndLib::Add( compound, box );

        if( !box.IsVoid() )
        {
            double x0, y0, z0, x1, y1, z1;
            box.Get( x0, y0, z0, x1, y1, z1 );
            part.box_min = { x0, y0, z0 };
            part.box_max = { x1, y1, z1 };
        }

        geometry.parts.push_back( std::move( part ) );
    }

    // XCAF gives unnamed instances an entry tag ("=>[0:1:1:8]"); name the board body plainly.
    auto unnamed = []( const std::string& aName )
    {
        return aName.empty() || aName.rfind( "=>", 0 ) == 0;
    };

    if( geometry.parts.empty() )
        throw std::runtime_error( "board geometry is empty: " + aStep.string() );

    // If no component was recognised as the body, the largest XY footprint is the board.
    if( std::none_of( geometry.parts.begin(), geometry.parts.end(),
                      []( const MB_PART& p ) { return p.board_body; } ) )
    {
        auto area = []( const MB_PART& p )
        {
            return ( p.box_max[0] - p.box_min[0] ) * ( p.box_max[1] - p.box_min[1] );
        };

        std::max_element( geometry.parts.begin(), geometry.parts.end(),
                          [&]( const MB_PART& a, const MB_PART& b ) { return area( a ) < area( b ); } )
                ->board_body = true;
    }

    for( MB_PART& part : geometry.parts )
    {
        if( part.board_body && unnamed( part.name ) )
            part.name = "board";
    }

    return geometry;
}


MB_GEOMETRY_CACHE::MB_GEOMETRY_CACHE( std::filesystem::path aDirectory ) :
        m_directory( std::move( aDirectory ) )
{
    if( m_directory.empty() )
        m_directory = std::filesystem::temp_directory_path() / "kicad-multiboard-geometry";

    std::filesystem::create_directories( m_directory );
}


std::filesystem::path MB_GEOMETRY_CACHE::StepFor( const std::filesystem::path& aPcb ) const
{
    const std::string key = std::to_string( std::hash<std::string>()(
            std::filesystem::absolute( aPcb ).lexically_normal().string() ) );
    return m_directory / ( aPcb.stem().string() + "-" + key + ".step" );
}


const MB_BOARD_GEOMETRY& MB_GEOMETRY_CACHE::Get( const std::string& aModule,
                                                 const std::filesystem::path& aPcb,
                                                 REPORTER* aReporter )
{
    const std::string key = std::filesystem::absolute( aPcb ).lexically_normal().string();
    const auto        stamp = std::filesystem::last_write_time( aPcb );
    auto              it = m_entries.find( key );

    if( it != m_entries.end() && it->second.stamp == stamp )
        return it->second.geometry;

    const std::filesystem::path step = StepFor( aPcb );

    if( !MbExportBoardStep( aPcb, step, aReporter ) )
        throw std::runtime_error( "STEP export of " + aPcb.string() + " failed" );

    ENTRY& entry = m_entries[key];
    entry.geometry = MbLoadBoardGeometry( aModule, step );
    entry.stamp = stamp;
    return entry.geometry;
}


namespace
{
Bnd_Box transformedBox( const MB_PART& aPart, const gp_Trsf& aTrsf )
{
    Bnd_Box box;
    box.Update( aPart.box_min[0], aPart.box_min[1], aPart.box_min[2], aPart.box_max[0],
                aPart.box_max[1], aPart.box_max[2] );
    return box.Transformed( aTrsf );
}
} // namespace


std::vector<MB_INTERFERENCE> MbCheckInterference(
        const MB_RESOLVED_ASSEMBLY& aResolved, const MB_ASSEMBLY& aAssembly,
        const std::function<const MB_BOARD_GEOMETRY&( const MB_RESOLVED_BOARD& )>& aGeometry )
{
    std::vector<MB_INTERFERENCE> result;
    std::vector<const MB_RESOLVED_BOARD*> boards;

    for( const MB_RESOLVED_BOARD& b : aResolved.boards )
    {
        if( b.visible )
            boards.push_back( &b );
    }

    auto isMatedPair = [&]( const std::string& aBoardA, const std::string& aPartA,
                            const std::string& aBoardB, const std::string& aPartB )
    {
        for( const MB_MATE& m : aAssembly.mates )
        {
            if( ( m.fixed_module == aBoardA && m.fixed_entry == aPartA
                  && m.moving_module == aBoardB && m.moving_entry == aPartB )
                || ( m.fixed_module == aBoardB && m.fixed_entry == aPartB
                     && m.moving_module == aBoardA && m.moving_entry == aPartA ) )
            {
                return true;
            }
        }

        return false;
    };

    for( size_t i = 0; i < boards.size(); ++i )
    {
        for( size_t j = i + 1; j < boards.size(); ++j )
        {
            const MB_BOARD_GEOMETRY& ga = aGeometry( *boards[i] );
            const MB_BOARD_GEOMETRY& gb = aGeometry( *boards[j] );
            const TopLoc_Location    la( boards[i]->transform );
            const TopLoc_Location    lb( boards[j]->transform );

            for( const MB_PART& pa : ga.parts )
            {
                const Bnd_Box boxA = transformedBox( pa, boards[i]->transform );

                for( const MB_PART& pb : gb.parts )
                {
                    const Bnd_Box boxB = transformedBox( pb, boards[j]->transform );
                    const TopoDS_Shape sa = pa.shape.Moved( la );
                    const TopoDS_Shape sb = pb.shape.Moved( lb );

                    if( pa.board_body && pb.board_body )
                    {
                        // Board-to-board clearance (the bodies never legitimately touch).
                        Bnd_Box grown = boxA;
                        grown.Enlarge( aAssembly.min_board_clearance_mm );

                        if( grown.IsOut( boxB ) )
                            continue;

                        BRepExtrema_DistShapeShape dist( sa, sb );

                        if( dist.IsDone() && dist.Value() < aAssembly.min_board_clearance_mm )
                        {
                            MB_INTERFERENCE hit;
                            hit.kind = MB_INTERFERENCE_KIND::BOARD_CLEARANCE;
                            hit.board_a = boards[i]->module;
                            hit.part_a = pa.name;
                            hit.board_b = boards[j]->module;
                            hit.part_b = pb.name;
                            hit.distance_mm = dist.Value();
                            gp_Pnt p1 = dist.PointOnShape1( 1 ), p2 = dist.PointOnShape2( 1 );
                            hit.location = { ( p1.X() + p2.X() ) / 2, ( p1.Y() + p2.Y() ) / 2,
                                             ( p1.Z() + p2.Z() ) / 2 };
                            result.push_back( hit );
                        }

                        continue;
                    }

                    if( boxA.IsOut( boxB ) )
                        continue;

                    BRepAlgoAPI_Common common( sa, sb );

                    if( !common.IsDone() )
                        continue;

                    GProp_GProps props;
                    BRepGProp::VolumeProperties( common.Shape(), props );
                    const double volume = std::abs( props.Mass() );

                    if( volume < 1e-3 )
                        continue;

                    MB_INTERFERENCE hit;
                    hit.kind = isMatedPair( boards[i]->module, pa.name, boards[j]->module, pb.name )
                                       ? MB_INTERFERENCE_KIND::MATED
                                       : MB_INTERFERENCE_KIND::COLLISION;
                    hit.board_a = boards[i]->module;
                    hit.part_a = pa.name;
                    hit.board_b = boards[j]->module;
                    hit.part_b = pb.name;
                    hit.volume_mm3 = volume;
                    const gp_Pnt c = props.CentreOfMass();
                    hit.location = { c.X(), c.Y(), c.Z() };
                    hit.overlap = common.Shape();
                    result.push_back( hit );
                }
            }
        }
    }

    std::stable_sort( result.begin(), result.end(),
                      []( const MB_INTERFERENCE& a, const MB_INTERFERENCE& b )
                      { return static_cast<int>( a.kind ) < static_cast<int>( b.kind ); } );
    return result;
}


bool MbExportAssemblyStep( const MB_RESOLVED_ASSEMBLY& aResolved, const std::string& aName,
                           const std::filesystem::path& aOutput, MB_GEOMETRY_CACHE& aCache,
                           REPORTER* aReporter )
{
    ASSEMBLY_MANIFEST manifest = MbToAssemblyManifest( aResolved, aName );

    // Each board is exported once by the cache; hand the STEP files to the assembly exporter as
    // ready-made parts so the mated transforms are applied in one XCAF document.
    for( ASSEMBLY_INSTANCE& instance : manifest.instances )
    {
        const std::filesystem::path pcb = instance.source;
        aCache.Get( instance.id, pcb, aReporter );
        instance.kind = "part";
        instance.source = aCache.StepFor( pcb ).string();
    }

    return ASSEMBLY_EXPORTER::Export( manifest, aOutput.string(), aReporter );
}
