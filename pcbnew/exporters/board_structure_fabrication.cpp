/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Flat rigid-flex construction outputs.
 *
 * Every file written here is a Gerber X2 file produced by KiCad's own
 * GERBER_PLOTTER.  The Ucamco Gerber Layer Format Specification (revision
 * 2026.05, section 5.6.3) has no dedicated .FileFunction value for coverlay,
 * stiffener, PSA or EMI film, so these layers use the standard
 * "Other,<description>" value; regions/bends use "OtherDrawing,<topic>" and
 * the stack table uses "FabricationDrawing".  Material and thickness metadata
 * is carried in user file attributes (TF names without a leading '.') and in
 * per-object user attributes (TO), both of which the specification permits.
 */
#include "board_structure_fabrication.h"
#include <board.h>
#include <board_structure.h>
#include <base_units.h>
#include <build_version.h>
#include <backplane_document_metadata.h>
#include <font/font.h>
#include <font/text_attributes.h>
#include <geometry/eda_angle.h>
#include <geometry/shape_poly_set.h>
#include <macros.h>
#include <pcb_painter.h>
#include <pcbplot.h>
#include <plotters/plotter_gerber.h>
#include <reporter.h>
#include <wx/file.h>
#include <wx/filename.h>
#include <wx/filefn.h>
#include <fmt/format.h>
#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <set>

namespace
{
/// Gerber plotter that can also emit user object attributes (%TO...*%)
/// before a region.  KiCad's public plotter API only emits the standard
/// .N/.P/.C object attributes.
class STRUCTURE_GERBER_PLOTTER : public GERBER_PLOTTER
{
public:
    void ObjectAttribute( const wxString& aName, const wxString& aValue )
    {
        fmt::print( m_outputFile, "%TO{},{}*%\n", aName.utf8_string(), aValue.utf8_string() );
        m_hasObjectAttributes = true;
    }

    void ClearObjectAttributes()
    {
        if( m_hasObjectAttributes )
            fmt::print( m_outputFile, "%TD*%\n" );
        m_hasObjectAttributes = false;
    }

private:
    bool m_hasObjectAttributes = false;
};


bool WriteText( const wxString& path, const std::string& data )
{
    wxFile file( path, wxFile::write );
    return file.IsOpened() && file.Write( data.data(), data.size() ) == data.size() && file.Close();
}


/// Field values must not contain the Gerber reserved characters , * % and
/// are restricted to printable ASCII for maximum reader compatibility.
wxString GerberField( const std::string& aText )
{
    wxString result;
    for( char c : aText )
    {
        if( c == ',' || c == '*' || c == '%' || c < 0x20 || c > 0x7e )
            result += '_';
        else
            result += c;
    }
    return result.IsEmpty() ? wxString( wxS( "unspecified" ) ) : result;
}


wxString Mm( int64_t aNm, int aDigits = 3 )
{
    return wxString::FromCDouble( aNm * 1e-6, aDigits );
}


wxString Mm( double aMm, int aDigits = 3 )
{
    return wxString::FromCDouble( aMm, aDigits );
}


void PlotPolygon( GERBER_PLOTTER& plot, const BOARD_STRUCTURE_POLYGON& shape, bool positive )
{
    if( shape.outline.size() < 3 )
        return;
    // Dark (LPD) adds material, clear (LPC) removes it.  Polarity is only
    // switched when needed and always restored to dark.
    if( !positive )
        plot.SetLayerPolarity( false );
    plot.PlotPoly( shape.outline, FILL_T::FILLED_SHAPE, 0, nullptr );
    if( !shape.holes.empty() )
    {
        plot.SetLayerPolarity( !positive );
        for( const auto& hole : shape.holes )
            plot.PlotPoly( hole, FILL_T::FILLED_SHAPE, 0, nullptr );
    }
    if( !positive || !shape.holes.empty() )
        plot.SetLayerPolarity( true );
}


void PlotOutline( GERBER_PLOTTER& plot, const std::vector<VECTOR2I>& ring, int width )
{
    if( ring.size() < 2 )
        return;
    std::vector<VECTOR2I> closed = ring;
    closed.push_back( ring.front() );
    plot.PlotPoly( closed, FILL_T::NO_FILL, width, nullptr );
}


void PlotDashed( GERBER_PLOTTER& plot, const VECTOR2I& a, const VECTOR2I& b, int width )
{
    const double length = ( b - a ).EuclideanNorm();
    const double dash = pcbIUScale.mmToIU( 1.0 );
    const double gap = pcbIUScale.mmToIU( 0.6 );
    if( length <= 0 )
        return;
    const VECTOR2D dir = VECTOR2D( b - a ) / length;
    for( double s = 0; s < length; s += dash + gap )
    {
        const double e = std::min( length, s + dash );
        plot.ThickSegment( a + VECTOR2I( KiROUND( dir.x * s ), KiROUND( dir.y * s ) ),
                           a + VECTOR2I( KiROUND( dir.x * e ), KiROUND( dir.y * e ) ), width, nullptr );
    }
}


void PlotLabel( GERBER_PLOTTER& plot, const VECTOR2I& pos, const wxString& text, double heightMm,
                GR_TEXT_H_ALIGN_T halign = GR_TEXT_H_ALIGN_LEFT,
                const EDA_ANGLE& angle = ANGLE_HORIZONTAL )
{
    TEXT_ATTRIBUTES attrs;
    const int size = pcbIUScale.mmToIU( heightMm );
    attrs.m_Size = VECTOR2I( size, size );
    attrs.m_StrokeWidth = std::max( 1, KiROUND( size / 8.0 ) );
    attrs.m_Angle = angle;
    attrs.m_Halign = halign;
    attrs.m_Valign = GR_TEXT_V_ALIGN_CENTER;
    attrs.m_Multiline = false;
    plot.PlotText( pos, COLOR4D::UNSPECIFIED, text, attrs, nullptr, KIFONT::METRICS::Default() );
}


const BOARD_STRUCTURE_REGION* FindRegion( const BOARD_STRUCTURE& s, const std::string& id )
{
    for( const auto& region : s.regions )
        if( region.id == id )
            return &region;
    return nullptr;
}


VECTOR2I Centroid( const std::vector<VECTOR2I>& ring )
{
    VECTOR2D sum;
    for( const auto& p : ring )
        sum += VECTOR2D( p );
    return ring.empty() ? VECTOR2I() : VECTOR2I( KiROUND( sum.x / ring.size() ), KiROUND( sum.y / ring.size() ) );
}


/// Ordered top-to-bottom ply list of a regional stack.
std::vector<std::pair<const BOARD_STRUCTURE_MATERIAL*, int>> Plies( const BOARD_STRUCTURE_STACK& stack )
{
    std::vector<std::pair<const BOARD_STRUCTURE_MATERIAL*, int64_t>> sorted;
    std::vector<std::pair<const BOARD_STRUCTURE_MATERIAL*, int>> result;
    std::map<std::string, const BOARD_STRUCTURE_MATERIAL*> byId;
    for( const auto& m : stack.materials )
        byId[m.id] = &m;
    std::vector<std::tuple<int64_t, const BOARD_STRUCTURE_MATERIAL*, int>> layers;
    for( const auto& l : stack.layers )
        if( auto it = byId.find( l.material_id ); it != byId.end() )
            layers.emplace_back( l.z_offset_nm, it->second, l.global_copper_layer );
    if( layers.empty() )
    {
        for( const auto& m : stack.materials )
            result.emplace_back( &m, -1 );
        return result;
    }
    std::stable_sort( layers.begin(), layers.end(),
                      []( const auto& a, const auto& b ) { return std::get<0>( a ) > std::get<0>( b ); } );
    for( const auto& [z, m, cu] : layers )
        result.emplace_back( m, cu );
    return result;
}
} // namespace


bool ExportBoardStructureFabrication( BOARD& board, const wxString& directory,
                                      const VECTOR2I& offset, REPORTER& reporter )
{
    const auto& structure = board.GetBoardStructure();
    if( structure.Empty() )
        return true;
    const auto validation = structure.Validate();
    if( !validation.IsValid() )
    {
        for( const auto& error : validation.errors )
            reporter.Report( wxString::FromUTF8( error ), RPT_SEVERITY_ERROR );
        return false;
    }
    if( !wxFileName::DirExists( directory )
        && !wxFileName::Mkdir( directory, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL ) )
        return false;

    wxString base = wxFileName( board.GetFileName() ).GetName();
    if( base.IsEmpty() )
        base = wxS( "board" );

    nlohmann::json manifest = {
        { "format", "backplane-board-construction" }, { "version", 2 },
        { "units", "mm" }, { "state", "flat" },
        { "gerber_polarity", "dark is material; clear is removed material" },
        { "gerber_spec", "Ucamco Gerber Layer Format Specification 2026.05 (X2)" },
        { "origin_nm", { offset.x, offset.y } },
        { "board", board.GetFileName().ToStdString() },
        { "structure", structure.ToJson() }, { "files", nlohmann::json::array() }
    };

    KIGFX::PCB_RENDER_SETTINGS renderSettings;
    renderSettings.SetDefaultPenWidth( pcbIUScale.mmToIU( 0.1 ) );

    // Open one Gerber X2 file with the standard header attributes followed by
    // the file function, polarity and any user file attributes.
    auto plotFile = [&]( const wxString& fileName, const wxString& fileFunction, bool positivePolarity,
                         const std::vector<std::pair<wxString, wxString>>& userAttributes,
                         const std::string& role, const nlohmann::json& objects,
                         const std::function<void( STRUCTURE_GERBER_PLOTTER& )>& draw ) -> bool
    {
        const wxString path = wxFileName( directory, fileName ).GetFullPath();
        STRUCTURE_GERBER_PLOTTER p;
        p.SetRenderSettings( &renderSettings );
        p.SetViewport( offset, pcbIUScale.IU_PER_MILS / 10.0, 1.0, false );
        p.SetGerberCoordinatesFormat( 6, false );
        p.SetCreator( wxS( "Backplane KiCad" ) );
        p.UseX2format( true );
        p.UseX2NetAttributes( false );
        p.DisableApertMacros( false );
        p.ClearHeaderLinesList();
        AddGerberX2Header( &p, &board, false );
        p.AddLineToHeader( wxString::Format( wxS( "%%TF.FileFunction,%s*%%" ), fileFunction ) );
        if( !fileFunction.StartsWith( wxS( "OtherDrawing" ) )
            && !fileFunction.StartsWith( wxS( "FabricationDrawing" ) ) )
        {
            p.AddLineToHeader( positivePolarity ? wxS( "%TF.FilePolarity,Positive*%" )
                                                : wxS( "%TF.FilePolarity,Negative*%" ) );
        }
        p.AddLineToHeader( wxS( "%TF.Part,Single*%" ) );
        for( const auto& [name, value] : userAttributes )
            p.AddLineToHeader( wxString::Format( wxS( "%%TF%s,%s*%%" ), name, value ) );
        if( !p.OpenFile( path ) || !p.StartPlot( wxS( "1" ) ) )
        {
            reporter.Report( wxString::Format( _( "Cannot write %s" ), path ), RPT_SEVERITY_ERROR );
            return false;
        }
        draw( p );
        p.ClearObjectAttributes();
        if( !p.EndPlot() )
            return false;
        manifest["files"].push_back( { { "path", fileName.ToStdString() },
                                        { "role", role },
                                        { "file_function", fileFunction.ToStdString() },
                                        { "objects", objects } } );
        if( objects.is_array() && objects.size() == 1 )
            manifest["files"].back()["object_id"] = objects[0];
        return true;
    };

    const auto sideName = []( bool top ) { return top ? wxString( wxS( "Top" ) ) : wxString( wxS( "Bot" ) ); };

    // 1. Regional stack material areas: one file per region, so each zone's
    //    laminate is an independently selectable outline for the fabricator.
    for( size_t i = 0; i < structure.regions.size(); ++i )
    {
        const auto& region = structure.regions[i];
        const auto* stack = structure.StackForRegion( region );
        const wxString fn = wxString::Format( wxS( "%s-Flex_Zone_%zu.gbr" ), base, i + 1 );
        std::vector<std::pair<wxString, wxString>> attrs = {
            { wxS( "Backplane.Zone" ), GerberField( region.name.empty() ? region.id : region.name ) },
            { wxS( "Backplane.Stack" ), GerberField( stack ? stack->name : region.stack_id ) },
            { wxS( "Backplane.StackKind" ), stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX
                                                    ? wxS( "Flex" ) : wxS( "Rigid" ) },
            { wxS( "Backplane.ThicknessMM" ), Mm( stack ? BOARD_STRUCTURE::StackThicknessMm( *stack ) : 0.0 ) }
        };
        if( !plotFile( fn, wxString::Format( wxS( "Other,Zone-%zu-%s" ), i + 1,
                                             stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX
                                                     ? wxS( "Flex" ) : wxS( "Rigid" ) ),
                       true, attrs, "stack-region-material-area", nlohmann::json::array( { region.id } ),
                       [&]( STRUCTURE_GERBER_PLOTTER& p ) { PlotPolygon( p, region.shape, true ); } ) )
            return false;
    }

    // 2. Coverlay, one consolidated layer per side.  Dark is coverlay film;
    //    openings are clear (LPC) so pads remain exposed.
    for( bool top : { true, false } )
    {
        std::vector<const BOARD_STRUCTURE_COVERLAY*> items;
        for( const auto& c : structure.coverlays )
            if( c.top == top )
                items.push_back( &c );
        if( items.empty() )
            continue;
        nlohmann::json ids = nlohmann::json::array();
        for( const auto* c : items )
            ids.push_back( c->id );
        const auto* first = items.front();
        if( !plotFile( wxString::Format( wxS( "%s-Flex_Coverlay_%s.gbr" ), base, sideName( top ) ),
                       wxString::Format( wxS( "Other,Coverlay-%s" ), sideName( top ) ), true,
                       { { wxS( "Backplane.Material" ), GerberField( first->material ) },
                         { wxS( "Backplane.ThicknessMM" ), Mm( first->thickness_nm ) },
                         { wxS( "Backplane.Adhesive" ), GerberField( first->adhesive ) },
                         { wxS( "Backplane.AdhesiveThicknessMM" ), Mm( first->adhesive_thickness_nm ) } },
                       "coverlay-material-area", ids,
                       [&]( STRUCTURE_GERBER_PLOTTER& p )
                       {
                           for( const auto* c : items )
                           {
                               p.ObjectAttribute( wxS( "Backplane.Coverlay" ),
                                                  wxString::Format( wxS( "%s,%s,%s,RegistrationMM=%s" ),
                                                                    GerberField( c->id ),
                                                                    GerberField( c->material ),
                                                                    Mm( c->thickness_nm ),
                                                                    Mm( c->registration_tolerance_nm ) ) );
                               PlotPolygon( p, c->coverage, true );
                               for( const auto& opening : c->openings )
                                   PlotPolygon( p, opening, false );
                               p.ClearObjectAttributes();
                           }
                       } ) )
            return false;
    }

    // 3. Stiffeners and their bonding adhesive, one layer per side.
    for( bool top : { true, false } )
    {
        std::vector<const BOARD_STRUCTURE_STIFFENER*> items;
        for( const auto& s : structure.stiffeners )
            if( s.top == top )
                items.push_back( &s );
        if( items.empty() )
            continue;
        nlohmann::json ids = nlohmann::json::array();
        bool anyAdhesive = false;
        for( const auto* s : items )
        {
            ids.push_back( s->id );
            anyAdhesive |= s->adhesive_thickness_nm > 0;
        }
        const auto* first = items.front();
        auto drawStiffeners = [&]( STRUCTURE_GERBER_PLOTTER& p, bool adhesive )
        {
            for( const auto* s : items )
            {
                if( adhesive && s->adhesive_thickness_nm <= 0 )
                    continue;
                p.ObjectAttribute( wxS( "Backplane.Stiffener" ),
                                   wxString::Format( wxS( "%s,%s,%s,%s,%s" ), GerberField( s->id ),
                                                     GerberField( adhesive ? s->adhesive : s->material ),
                                                     Mm( adhesive ? s->adhesive_thickness_nm : s->thickness_nm ),
                                                     GerberField( s->role ),
                                                     GerberField( s->region_id ) ) );
                PlotPolygon( p, s->shape, true );
                p.ClearObjectAttributes();
            }
        };
        if( !plotFile( wxString::Format( wxS( "%s-Flex_Stiffener_%s.gbr" ), base, sideName( top ) ),
                       wxString::Format( wxS( "Other,Stiffener-%s" ), sideName( top ) ), true,
                       { { wxS( "Backplane.Material" ), GerberField( first->material ) },
                         { wxS( "Backplane.ThicknessMM" ), Mm( first->thickness_nm ) },
                         { wxS( "Backplane.ThicknessMinMM" ), Mm( first->min_thickness_nm ) },
                         { wxS( "Backplane.ThicknessMaxMM" ), Mm( first->max_thickness_nm ) } },
                       "stiffener-material-area", ids,
                       [&]( STRUCTURE_GERBER_PLOTTER& p ) { drawStiffeners( p, false ); } ) )
            return false;
        if( anyAdhesive
            && !plotFile( wxString::Format( wxS( "%s-Flex_Stiffener_Adhesive_%s.gbr" ), base, sideName( top ) ),
                          wxString::Format( wxS( "Other,Stiffener-Adhesive-%s" ), sideName( top ) ), true,
                          { { wxS( "Backplane.Material" ), GerberField( first->adhesive ) },
                            { wxS( "Backplane.ThicknessMM" ), Mm( first->adhesive_thickness_nm ) } },
                          "stiffener-adhesive-material-area", ids,
                          [&]( STRUCTURE_GERBER_PLOTTER& p ) { drawStiffeners( p, true ); } ) )
            return false;
    }

    // 4. PSA and EMI shielding films.
    for( BOARD_STRUCTURE_FILM_KIND kind : { BOARD_STRUCTURE_FILM_KIND::PSA, BOARD_STRUCTURE_FILM_KIND::EMI_SHIELD } )
    {
        for( bool top : { true, false } )
        {
            std::vector<const BOARD_STRUCTURE_FILM*> items;
            for( const auto& f : structure.films )
                if( f.kind == kind && f.top == top )
                    items.push_back( &f );
            if( items.empty() )
                continue;
            const bool psa = kind == BOARD_STRUCTURE_FILM_KIND::PSA;
            nlohmann::json ids = nlohmann::json::array();
            for( const auto* f : items )
                ids.push_back( f->id );
            if( !plotFile( wxString::Format( wxS( "%s-Flex_%s_%s.gbr" ), base,
                                             psa ? wxS( "PSA" ) : wxS( "EMI_Shield" ), sideName( top ) ),
                           wxString::Format( wxS( "Other,%s-%s" ), psa ? wxS( "PSA" ) : wxS( "EMI-Shield" ),
                                             sideName( top ) ),
                           true,
                           { { wxS( "Backplane.Material" ), GerberField( items.front()->material ) },
                             { wxS( "Backplane.ThicknessMM" ), Mm( items.front()->thickness_nm ) } },
                           psa ? "psa-material-area" : "emi-shield-material-area", ids,
                           [&]( STRUCTURE_GERBER_PLOTTER& p )
                           {
                               for( const auto* f : items )
                               {
                                   p.ObjectAttribute( wxS( "Backplane.Film" ),
                                                      wxString::Format( wxS( "%s,%s,%s%s" ), GerberField( f->id ),
                                                                        GerberField( f->material ),
                                                                        Mm( f->thickness_nm ),
                                                                        f->ground_net.empty() ? wxString()
                                                                        : wxS( ",GND=" ) + GerberField( f->ground_net ) ) );
                                   PlotPolygon( p, f->shape, true );
                                   p.ClearObjectAttributes();
                               }
                           } ) )
                return false;
        }
    }

    // 5. Mechanical drawing: rigid/flex zone outlines, bend lines and bend
    //    zones with their fold specification.  Reference geometry only.
    nlohmann::json bendIds = nlohmann::json::array();
    for( const auto& bend : structure.bends )
        bendIds.push_back( bend.id );
    nlohmann::json regionIds = nlohmann::json::array();
    for( const auto& region : structure.regions )
        regionIds.push_back( region.id );

    const int thin = pcbIUScale.mmToIU( 0.1 );
    const int medium = pcbIUScale.mmToIU( 0.2 );

    if( !plotFile( wxString::Format( wxS( "%s-Flex_Regions_Bends.gbr" ), base ),
                   wxS( "OtherDrawing,RigidFlex-Regions-Bends" ), true,
                   { { wxS( "Backplane.Bends" ), wxString::Format( wxS( "%zu" ), structure.bends.size() ) },
                     { wxS( "Backplane.Zones" ), wxString::Format( wxS( "%zu" ), structure.regions.size() ) } },
                   "regions-and-bends-drawing", regionIds,
                   [&]( STRUCTURE_GERBER_PLOTTER& p )
                   {
                       for( const auto& region : structure.regions )
                       {
                           const auto* stack = structure.StackForRegion( region );
                           p.ObjectAttribute( wxS( "Backplane.Zone" ),
                                              wxString::Format( wxS( "%s,%s" ), GerberField( region.name ),
                                                                GerberField( stack ? stack->name : region.stack_id ) ) );
                           PlotOutline( p, region.shape.outline, medium );
                           for( const auto& hole : region.shape.holes )
                               PlotOutline( p, hole, medium );
                           p.ClearObjectAttributes();
                           wxString label = wxString::FromUTF8( region.name );
                           if( stack )
                               label += wxString::Format( wxS( " [%s %s mm]" ), wxString::FromUTF8( stack->name ),
                                                          Mm( BOARD_STRUCTURE::StackThicknessMm( *stack ) ) );
                           // Narrow flex regions are labelled just outside their
                           // upper edge so the text never overprints bend lines.
                           BOX2I box( region.shape.outline.front(), VECTOR2I( 0, 0 ) );
                           for( const VECTOR2I& pt : region.shape.outline )
                               box.Merge( pt );
                           const bool flexRegion = stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX;
                           PlotLabel( p,
                                      flexRegion ? VECTOR2I( box.Centre().x, box.GetTop() - pcbIUScale.mmToIU( 1.0 ) )
                                                 : Centroid( region.shape.outline ),
                                      label, 1.0, GR_TEXT_H_ALIGN_CENTER );
                       }
                       for( const auto& bend : structure.bends )
                       {
                           BOARD_STRUCTURE_POLYGON strip;
                           p.ObjectAttribute( wxS( "Backplane.Bend" ),
                                              wxString::Format( wxS( "%s,AngleDeg=%s,InnerRadiusMM=%s,Sequence=%d" ),
                                                                GerberField( bend.id ),
                                                                wxString::FromCDouble( bend.angle_degrees, 2 ),
                                                                Mm( bend.inner_radius_mm ), bend.sequence ) );
                           p.ThickSegment( bend.start, bend.end, medium, nullptr );
                           if( structure.BendStrip( bend, strip ) )
                           {
                               PlotDashed( p, strip.outline[2], strip.outline[3], thin );
                               PlotDashed( p, strip.outline[3], strip.outline[0], thin );
                               PlotDashed( p, strip.outline[1], strip.outline[2], thin );
                           }
                           p.ClearObjectAttributes();
                           // Label beyond the start of the bend line so it never
                           // collides with the zone labels inside the board.
                           const VECTOR2D axis = VECTOR2D( bend.end - bend.start );
                           const double   axisLength = axis.EuclideanNorm();
                           const VECTOR2D outward = axisLength > 0 ? -axis / axisLength : VECTOR2D( 0, 1 );
                           const VECTOR2I anchor = bend.start + VECTOR2I( outward * pcbIUScale.mmToIU( 1.5 ) );
                           PlotLabel( p, anchor,
                                      wxString::Format( wxS( "%s (#%d): %s deg R%s" ), wxString::FromUTF8( bend.id ),
                                                        bend.sequence,
                                                        wxString::FromCDouble( bend.angle_degrees, 1 ),
                                                        Mm( bend.inner_radius_mm, 2 ) ),
                                      0.8, GR_TEXT_H_ALIGN_CENTER );
                       }
                   } ) )
        return false;

    // 6. Fabrication drawing: board outline plus a multi-zone stackup and
    //    fab-notes table placed to the right of the board.
    SHAPE_POLY_SET boardOutline;
    board.GetBoardPolygonOutlines( boardOutline, false );
    BOX2I bbox = boardOutline.OutlineCount() ? boardOutline.BBox() : BOX2I();
    for( const auto& region : structure.regions )
        for( const auto& pt : region.shape.outline )
            bbox.Merge( pt );

    std::vector<wxString> lines;
    std::vector<bool> headings;
    auto line = [&]( const wxString& text, bool heading = false )
    {
        lines.push_back( text );
        headings.push_back( heading );
    };
    line( _( "RIGID-FLEX FABRICATION NOTES" ), true );
    line( wxEmptyString );
    for( const auto& stack : structure.stacks )
    {
        wxString zones;
        for( const auto& region : structure.regions )
            if( region.stack_id == stack.id )
                zones += ( zones.IsEmpty() ? wxString() : wxString( wxS( ", " ) ) ) + wxString::FromUTF8( region.name );
        line( wxString::Format( wxS( "SUB-STACK %s (%s)  TOTAL %s mm  ZONES: %s" ),
                                wxString::FromUTF8( stack.name ),
                                stack.kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? wxS( "FLEX" ) : wxS( "RIGID" ),
                                Mm( BOARD_STRUCTURE::StackThicknessMm( stack ) ), zones ),
              true );
        line( wxS( "#\tLAYER\tMATERIAL\tTYPE\tTHK mm\tDk\tDf" ) );
        int row = 1;
        for( const auto& [m, cu] : Plies( stack ) )
        {
            const wxString layer = cu >= 0 ? board.GetLayerName( static_cast<PCB_LAYER_ID>( cu ) ) : wxString( wxS( "-" ) );
            line( wxString::Format( wxS( "%d\t%s\t%s\t%s\t%s\t%s\t%s" ), row++, layer,
                                    wxString::FromUTF8( m->material ).Left( 34 ),
                                    wxString::FromUTF8( m->category ).Left( 12 ), Mm( m->thickness_nm ),
                                    m->dielectric_constant > 0 ? wxString::FromCDouble( m->dielectric_constant, 2 )
                                                               : wxString( wxS( "-" ) ),
                                    m->loss_tangent > 0 ? wxString::FromCDouble( m->loss_tangent, 4 )
                                                        : wxString( wxS( "-" ) ) ) );
        }
        line( wxEmptyString );
    }
    if( !structure.coverlays.empty() )
    {
        line( _( "COVERLAY" ), true );
        for( const auto& c : structure.coverlays )
            line( wxString::Format( wxS( "  %s %s: %s %s mm + %s %s mm, %s, registration +/-%s mm" ),
                                    wxString::FromUTF8( c.id ), c.top ? wxS( "TOP" ) : wxS( "BOT" ),
                                    wxString::FromUTF8( c.material ), Mm( c.thickness_nm ),
                                    wxString::FromUTF8( c.adhesive ), Mm( c.adhesive_thickness_nm ),
                                    c.openings.empty()        ? wxString( wxS( "no openings" ) )
                                    : c.openings.size() == 1 ? wxString( wxS( "1 opening" ) )
                                                             : wxString::Format( wxS( "%zu openings" ), c.openings.size() ),
                                    Mm( c.registration_tolerance_nm ) ) );
        line( wxEmptyString );
    }
    if( !structure.stiffeners.empty() )
    {
        line( _( "STIFFENERS" ), true );
        for( const auto& s : structure.stiffeners )
            line( wxString::Format( wxS( "  %s %s: %s %s mm (%s..%s) bonded with %s %s mm%s" ),
                                    wxString::FromUTF8( s.id ), s.top ? wxS( "TOP" ) : wxS( "BOT" ),
                                    wxString::FromUTF8( s.material ), Mm( s.thickness_nm ),
                                    Mm( s.min_thickness_nm ), Mm( s.max_thickness_nm ),
                                    wxString::FromUTF8( s.adhesive ), Mm( s.adhesive_thickness_nm ),
                                    s.role.empty() ? wxString() : wxS( ", " ) + wxString::FromUTF8( s.role ) ) );
        line( wxEmptyString );
    }
    if( !structure.films.empty() )
    {
        line( _( "PSA / EMI SHIELD FILMS" ), true );
        for( const auto& f : structure.films )
            line( wxString::Format( wxS( "  %s %s %s: %s %s mm%s" ), wxString::FromUTF8( f.id ),
                                    f.kind == BOARD_STRUCTURE_FILM_KIND::PSA ? wxS( "PSA" ) : wxS( "EMI" ),
                                    f.top ? wxS( "TOP" ) : wxS( "BOT" ), wxString::FromUTF8( f.material ),
                                    Mm( f.thickness_nm ),
                                    f.ground_net.empty() ? wxString()
                                                         : wxS( ", grounded to " ) + wxString::FromUTF8( f.ground_net ) ) );
        line( wxEmptyString );
    }
    if( !structure.bends.empty() )
    {
        line( _( "BENDS (flat developed state, neutral-axis allowance)" ), true );
        std::vector<const BOARD_STRUCTURE_BEND*> ordered;
        for( const auto& b : structure.bends )
            ordered.push_back( &b );
        std::stable_sort( ordered.begin(), ordered.end(),
                          []( const auto* a, const auto* b ) { return a->sequence < b->sequence; } );
        for( const auto* b : ordered )
        {
            const double t = structure.BendStackThicknessMm( *b );
            const double neutral = b->neutral_axis_offset_mm >= 0 ? b->neutral_axis_offset_mm : t / 2.0;
            const auto* region = FindRegion( structure, b->region_id );
            line( wxString::Format( wxS( "  #%d %s in %s: angle %s deg, inner R %s mm, neutral axis +%s mm, "
                                         "allowance %s mm, min R/t %s" ),
                                    b->sequence, wxString::FromUTF8( b->id ),
                                    region ? wxString::FromUTF8( region->name ) : wxString::FromUTF8( b->region_id ),
                                    wxString::FromCDouble( b->angle_degrees, 1 ), Mm( b->inner_radius_mm, 2 ),
                                    Mm( neutral, 3 ), Mm( BOARD_STRUCTURE::BendStripLengthMm( *b, t ), 3 ),
                                    t > 0 ? wxString::FromCDouble( b->inner_radius_mm / t, 1 ) : wxString( wxS( "-" ) ) ) );
        }
        line( wxEmptyString );
    }
    line( _( "All construction layers are in the flat developed state and register to the copper Gerbers." ) );
    line( _( "Bend and zone drawings are reference geometry; they are not milling or copper layers." ) );

    const double textMm = 1.2;
    const int pitch = pcbIUScale.mmToIU( textMm * 1.7 );
    const VECTOR2I tableOrigin( bbox.GetRight() + pcbIUScale.mmToIU( 10 ), bbox.GetTop() );

    if( !plotFile( wxString::Format( wxS( "%s-Flex_Fab_Notes.gbr" ), base ), wxS( "FabricationDrawing" ), true,
                   { { wxS( "Backplane.Content" ), wxS( "MultiZoneStackup" ) } },
                   "fabrication-notes-drawing", nlohmann::json::array(),
                   [&]( STRUCTURE_GERBER_PLOTTER& p )
                   {
                       for( int i = 0; i < boardOutline.OutlineCount(); ++i )
                       {
                           const SHAPE_LINE_CHAIN& chain = boardOutline.COutline( i );
                           std::vector<VECTOR2I> ring;
                           for( int k = 0; k < chain.PointCount(); ++k )
                               ring.push_back( chain.CPoint( k ) );
                           PlotOutline( p, ring, medium );
                       }
                       for( size_t i = 0; i < structure.regions.size(); ++i )
                       {
                           const auto& region = structure.regions[i];
                           PlotOutline( p, region.shape.outline, thin );
                           PlotLabel( p, Centroid( region.shape.outline ),
                                      wxString::Format( wxS( "Z%zu" ), i + 1 ), 1.5, GR_TEXT_H_ALIGN_CENTER );
                       }
                       // Construction key: stiffeners (dashed), coverlay windows
                       // (hatched outline) and bend lines dimensioned from the
                       // board's left datum.
                       // Key labels sit above the board on leader lines, one row
                       // each, so none overprints an outline.
                       int keyRow = 0;
                       auto keyLabel = [&]( const VECTOR2I& aAnchor, const wxString& aText )
                       {
                           const int labelY = bbox.GetTop() - pcbIUScale.mmToIU( 2.0 + 1.6 * keyRow++ );
                           p.ThickSegment( aAnchor, VECTOR2I( aAnchor.x, labelY + pcbIUScale.mmToIU( 0.6 ) ), thin,
                                           nullptr );
                           PlotLabel( p, VECTOR2I( aAnchor.x + pcbIUScale.mmToIU( 0.4 ), labelY ), aText, 0.8 );
                       };
                       for( const auto& stiffener : structure.stiffeners )
                       {
                           const auto& ring = stiffener.shape.outline;
                           for( size_t k = 0; k < ring.size(); ++k )
                               PlotDashed( p, ring[k], ring[( k + 1 ) % ring.size()], thin );
                           BOX2I box( ring.front(), VECTOR2I( 0, 0 ) );
                           for( const VECTOR2I& pt : ring )
                               box.Merge( pt );
                           keyLabel( VECTOR2I( box.Centre().x, box.GetTop() ),
                                     wxString::Format( wxS( "%s (%s %s)" ), wxString::FromUTF8( stiffener.id ),
                                                       wxString::FromUTF8( stiffener.material ),
                                                       stiffener.top ? wxS( "TOP" ) : wxS( "BOT" ) ) );
                       }
                       for( const auto& coverlay : structure.coverlays )
                       {
                           for( const auto& opening : coverlay.openings )
                           {
                               PlotOutline( p, opening.outline, thin );
                               BOX2I box( opening.outline.front(), VECTOR2I( 0, 0 ) );
                               for( const VECTOR2I& pt : opening.outline )
                                   box.Merge( pt );
                               for( int x = box.GetLeft(); x < box.GetRight(); x += pcbIUScale.mmToIU( 0.8 ) )
                                   p.ThickSegment( VECTOR2I( x, box.GetTop() ), VECTOR2I( x, box.GetBottom() ),
                                                   pcbIUScale.mmToIU( 0.05 ), nullptr );
                               keyLabel( VECTOR2I( box.Centre().x, box.GetTop() ),
                                         wxString::Format( wxS( "%s WINDOW (%s)" ), wxString::FromUTF8( coverlay.id ),
                                                           coverlay.top ? wxS( "TOP" ) : wxS( "BOT" ) ) );
                           }
                       }
                       const int datumX = bbox.GetLeft();
                       for( size_t i = 0; i < structure.bends.size(); ++i )
                       {
                           const auto& bend = structure.bends[i];
                           PlotDashed( p, bend.start, bend.end, thin );
                           const VECTOR2I low( bend.start.x, std::max( bend.start.y, bend.end.y ) );
                           const int      dimY = bbox.GetBottom() + pcbIUScale.mmToIU( 3.0 + 2.5 * i );
                           // Extension line and dimension from the left datum.
                           p.ThickSegment( low, VECTOR2I( low.x, dimY + pcbIUScale.mmToIU( 0.5 ) ), thin, nullptr );
                           p.ThickSegment( VECTOR2I( datumX, dimY ), VECTOR2I( low.x, dimY ), thin, nullptr );
                           PlotLabel( p, VECTOR2I( ( datumX + low.x ) / 2, dimY - pcbIUScale.mmToIU( 0.8 ) ),
                                      wxString::Format( wxS( "%s: %s mm, %s deg, R%s" ), wxString::FromUTF8( bend.id ),
                                                        Mm( ( low.x - datumX ) * 1e-6 ),
                                                        wxString::FromCDouble( bend.angle_degrees, 1 ),
                                                        Mm( bend.inner_radius_mm, 2 ) ),
                                      0.9, GR_TEXT_H_ALIGN_CENTER );
                       }
                       if( !structure.bends.empty() )
                           p.ThickSegment( VECTOR2I( datumX, bbox.GetBottom() ),
                                           VECTOR2I( datumX, bbox.GetBottom() + pcbIUScale.mmToIU( 3.5 + 2.5 * structure.bends.size() ) ),
                                           thin, nullptr );
                       int y = tableOrigin.y;
                       int maxWidthChars = 0;
                       for( const auto& text : lines )
                           maxWidthChars = std::max<int>( maxWidthChars, text.length() );
                       const int tableWidth = KiROUND( maxWidthChars * pcbIUScale.mmToIU( textMm ) * 0.92 );
                       for( size_t i = 0; i < lines.size(); ++i )
                       {
                           if( headings[i] && i > 0 )
                               p.ThickSegment( VECTOR2I( tableOrigin.x, y - pitch / 2 ),
                                               VECTOR2I( tableOrigin.x + tableWidth, y - pitch / 2 ), thin, nullptr );
                           if( lines[i].Contains( wxS( "\t" ) ) )
                           {
                               // Ply table row: one text per column at fixed
                               // offsets (stroke font is proportional).
                               static const double columnChars[] = { 1, 4, 12, 47, 61, 70, 77 };
                               wxArrayString fields = wxSplit( lines[i], '\t', '\0' );
                               for( size_t k = 0; k < fields.size() && k < std::size( columnChars ); ++k )
                                   PlotLabel( p,
                                              VECTOR2I( tableOrigin.x
                                                                + KiROUND( columnChars[k] * pcbIUScale.mmToIU( textMm ) * 0.92 ),
                                                        y ),
                                              fields[k], textMm );
                           }
                           else if( !lines[i].IsEmpty() )
                           {
                               PlotLabel( p, VECTOR2I( tableOrigin.x, y ), lines[i], headings[i] ? textMm * 1.15 : textMm );
                           }
                           y += pitch;
                       }
                       // Zone legend under the table.
                       y += pitch / 2;
                       for( size_t i = 0; i < structure.regions.size(); ++i )
                       {
                           const auto& region = structure.regions[i];
                           const auto* stack = structure.StackForRegion( region );
                           PlotLabel( p, VECTOR2I( tableOrigin.x, y ),
                                      wxString::Format( wxS( "Z%zu = %s -> %s" ), i + 1, wxString::FromUTF8( region.name ),
                                                        stack ? wxString::FromUTF8( stack->name )
                                                              : wxString::FromUTF8( region.stack_id ) ),
                                      textMm );
                           y += pitch;
                       }
                       p.ThickRect( tableOrigin - VECTOR2I( pitch / 2, pitch ),
                                    VECTOR2I( tableOrigin.x + tableWidth + pitch / 2, y ), thin, nullptr );
                   } ) )
        return false;

    manifest["fabrication_notes"] = {
        "Coverlay, stiffener, adhesive, PSA and EMI files use %TF.FileFunction,Other,<layer>-<side>*% "
        "because the Gerber specification defines no dedicated value for them.",
        "Bend-area Gerbers are reference geometry, not material or machining layers.",
        "The native copper artwork and all construction Gerbers use the flat developed state.",
        "Material names, thicknesses, adhesive, bend radius and angle are in structure."
    };
    if( !WriteText( wxFileName( directory, "board-construction.json" ).GetFullPath(),
                    manifest.dump( 2 ) + "\n" ) )
        return false;

    // Register the construction layers in the Gerber job file written by the
    // same export, so job-file driven CAM imports them with their functions.
    const wxString jobPath = wxFileName( directory, base + wxS( "-job.gbrjob" ) ).GetFullPath();
    if( wxFileName::FileExists( jobPath ) )
    {
        try
        {
            wxFile in( jobPath );
            wxString text;
            if( in.IsOpened() && in.ReadAll( &text ) )
            {
                nlohmann::ordered_json job = nlohmann::ordered_json::parse( text.ToStdString() );
                nlohmann::ordered_json& attrs = job["FilesAttributes"];
                if( !attrs.is_array() )
                    attrs = nlohmann::ordered_json::array();
                std::set<std::string> known;
                for( const auto& entry : attrs )
                    known.insert( entry.value( "Path", "" ) );
                for( const auto& file : manifest["files"] )
                {
                    const std::string path = file["path"].get<std::string>();
                    if( known.count( path ) )
                        continue;
                    attrs.push_back( { { "Path", path },
                                       { "FileFunction", file["file_function"].get<std::string>() },
                                       { "FilePolarity", "Positive" } } );
                }
                in.Close();
                if( !WriteText( jobPath, job.dump( 2 ) + "\n" ) )
                    return false;
            }
        }
        catch( const std::exception& error )
        {
            reporter.Report( wxString::Format( _( "Gerber job file %s not updated: %s" ), jobPath,
                                               wxString::FromUTF8( error.what() ) ),
                             RPT_SEVERITY_WARNING );
        }
    }
    reporter.Report( wxString::Format( _( "Exported %zu rigid-flex construction Gerber X2 files and manifest" ),
                                       manifest["files"].size() ),
                     RPT_SEVERITY_INFO );
    return true;
}
