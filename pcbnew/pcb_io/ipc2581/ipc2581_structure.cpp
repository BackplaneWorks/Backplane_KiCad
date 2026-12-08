/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * IPC-2581C export of the fork's rigid-flex construction (BOARD_STRUCTURE).
 *
 * The IPC-2581C schema models multi-zone boards directly:
 *  - every regional sub-stack becomes its own <Stackup>, referenced by one
 *    <StackupZone> per board region (Step/StackupZone/@stackupRef),
 *  - each stiffener produces a further "stiffened" <Stackup> and zone made of
 *    the parent region's stack plus bonding adhesive and stiffener plies,
 *  - coverlay, stiffener, adhesive, PSA and EMI-film plies are CAD <Layer>s
 *    with the DIELCOVERLAY, STIFFENER, DIELADHV and CONDFILM functions, and
 *    their artwork is written as <LayerFeature> contours,
 *  - each bend becomes a <BendArea> with a <CircularBend> (inner side,
 *    inner radius, inner angle) and the developed bend strip outline.
 */
#include "pcb_io_ipc2581.h"

#include <board.h>
#include <board_structure.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <wx/xml/xml.h>

#include <algorithm>
#include <cmath>

namespace
{
SHAPE_POLY_SET toPolySet( const BOARD_STRUCTURE_POLYGON& aShape )
{
    SHAPE_POLY_SET result;

    if( aShape.outline.size() < 3 )
        return result;

    SHAPE_LINE_CHAIN outline;

    for( const VECTOR2I& pt : aShape.outline )
        outline.Append( pt );

    outline.SetClosed( true );
    result.AddOutline( outline );

    for( const auto& hole : aShape.holes )
    {
        SHAPE_LINE_CHAIN chain;

        for( const VECTOR2I& pt : hole )
            chain.Append( pt );

        chain.SetClosed( true );
        result.AddHole( chain );
    }

    return result;
}


/// IPC-2581 layer function of a regional stack ply.
wxString plyFunction( const BOARD_STRUCTURE_STACK& aStack, const BOARD_STRUCTURE_MATERIAL& aMaterial )
{
    wxString category = wxString::FromUTF8( aMaterial.category ).Lower();
    wxString material = wxString::FromUTF8( aMaterial.material ).Lower();

    if( category.Contains( wxS( "coverlay" ) ) )
        return wxS( "DIELCOVERLAY" );

    if( category.Contains( wxS( "adhesive" ) ) || category.Contains( wxS( "bond" ) ) || category == wxS( "psa" ) )
        return wxS( "DIELADHV" );

    if( category.Contains( wxS( "stiffener" ) ) )
        return wxS( "STIFFENER" );

    if( category.Contains( wxS( "prepreg" ) ) )
        return wxS( "DIELPREG" );

    // Polyimide film is the base laminate of flex circuits; rigid FR4 is core.
    if( aStack.kind == BOARD_STRUCTURE_STACK_KIND::FLEX || material.Contains( wxS( "polyimide" ) )
        || material.Contains( wxS( "kapton" ) ) )
        return wxS( "DIELBASE" );

    return wxS( "DIELCORE" );
}


/// angleType is xsd:decimal [0,360) with at most three total digits.
wxString angleValue( double aDegrees )
{
    double a = std::fmod( std::abs( aDegrees ), 360.0 );

    if( a < 10.0 )
        return wxString::FromCDouble( std::round( a * 100.0 ) / 100.0, 2 );

    if( a < 100.0 )
        return wxString::FromCDouble( std::round( a * 10.0 ) / 10.0, 1 );

    return wxString::Format( wxS( "%d" ), std::min( 359, static_cast<int>( std::lround( a ) ) ) );
}
} // namespace


bool PCB_IO_IPC2581::structureIncluded() const
{
    return m_board && !m_board->GetBoardStructure().Empty()
           && m_revision == IPC2581::REVISION::C
           && included( IPC2581::SECTION::STACKUP )
           && m_board->GetBoardStructure().Validate().IsValid();
}


void PCB_IO_IPC2581::generateStructureSpecs( wxXmlNode* aCadHeaderNode )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    auto addSpec = [&]( const std::string& aKey, const std::string& aMaterial, const std::string& aType,
                        double aDk, double aDf )
    {
        wxString name = genString( wxString::FromUTF8( aKey ), "SPEC_FLEX" );
        m_structure_spec_names[aKey] = name;

        wxXmlNode* specNode = appendNode( aCadHeaderNode, "Spec" );
        addAttribute( specNode, "name", name );
        wxXmlNode* generalNode = appendNode( specNode, "General" );
        addAttribute( generalNode, "type", "MATERIAL" );
        wxXmlNode* propertyNode = appendNode( generalNode, "Property" );
        addAttribute( propertyNode, "text", wxString::FromUTF8( aMaterial.empty() ? aType : aMaterial ) );
        propertyNode = appendNode( generalNode, "Property" );
        addAttribute( propertyNode, "text", wxString::Format( "Type : %s", wxString::FromUTF8( aType ) ) );

        if( aDk > 0.0 )
        {
            wxXmlNode* dielectricNode = appendNode( specNode, "Dielectric" );
            addAttribute( dielectricNode, "type", "DIELECTRIC_CONSTANT" );
            propertyNode = appendNode( dielectricNode, "Property" );
            addAttribute( propertyNode, "value", floatVal( aDk ) );
        }

        if( aDf > 0.0 )
        {
            wxXmlNode* dielectricNode = appendNode( specNode, "Dielectric" );
            addAttribute( dielectricNode, "type", "LOSS_TANGENT" );
            propertyNode = appendNode( dielectricNode, "Property" );
            addAttribute( propertyNode, "value", floatVal( aDf ) );
        }
    };

    for( const BOARD_STRUCTURE_STACK& stack : structure.stacks )
    {
        for( const BOARD_STRUCTURE_MATERIAL& material : stack.materials )
        {
            if( material.category == "copper" )
                continue;

            addSpec( stack.id + "/" + material.id, material.material, material.category,
                     material.dielectric_constant, material.loss_tangent );
        }
    }

    for( const BOARD_STRUCTURE_COVERLAY& coverlay : structure.coverlays )
        addSpec( "coverlay/" + coverlay.id, coverlay.material, "Coverlay", 0.0, 0.0 );

    for( const BOARD_STRUCTURE_STIFFENER& stiffener : structure.stiffeners )
    {
        addSpec( "stiffener/" + stiffener.id, stiffener.material, "Stiffener", 0.0, 0.0 );

        if( stiffener.adhesive_thickness_nm > 0 )
            addSpec( "stiffener-adhesive/" + stiffener.id, stiffener.adhesive, "Adhesive", 0.0, 0.0 );
    }

    for( const BOARD_STRUCTURE_FILM& film : structure.films )
    {
        addSpec( "film/" + film.id, film.material,
                 film.kind == BOARD_STRUCTURE_FILM_KIND::PSA ? "Pressure sensitive adhesive" : "EMI shielding film",
                 0.0, 0.0 );
    }
}


void PCB_IO_IPC2581::generateStructureLayers( wxXmlNode* aCadDataNode )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    auto addLayer = [&]( const std::string& aKey, const wxString& aName, const wxString& aFunction,
                         const wxString& aSide )
    {
        wxString name = genString( aName, "LAYER" );
        m_structure_layer_names[aKey] = name;

        wxXmlNode* layerNode = appendNode( aCadDataNode, "Layer" );
        addAttribute( layerNode, "name", name );
        addAttribute( layerNode, "layerFunction", aFunction );
        addAttribute( layerNode, "side", aSide );
        addAttribute( layerNode, "polarity", "POSITIVE" );

        auto spec = m_structure_spec_names.find( aKey );

        if( spec != m_structure_spec_names.end() )
        {
            wxXmlNode* specRef = appendNode( layerNode, "SpecRef" );
            addAttribute( specRef, "id", spec->second );
        }
    };

    // Regional stack plies: dielectric and adhesive layers are physical
    // layers of their own sub-stack; copper reuses the board's copper layers.
    for( const BOARD_STRUCTURE_STACK& stack : structure.stacks )
    {
        int index = 1;

        for( const BOARD_STRUCTURE_MATERIAL& material : stack.materials )
        {
            if( material.category == "copper" )
                continue;

            addLayer( stack.id + "/" + material.id,
                      wxString::Format( wxS( "%s_%s_%d" ), wxString::FromUTF8( stack.name ),
                                        wxString::FromUTF8( material.material ), index++ ),
                      plyFunction( stack, material ), wxS( "INTERNAL" ) );
        }
    }

    for( const BOARD_STRUCTURE_COVERLAY& coverlay : structure.coverlays )
    {
        addLayer( "coverlay/" + coverlay.id,
                  wxString::Format( wxS( "COVERLAY_%s_%s" ), coverlay.top ? wxS( "TOP" ) : wxS( "BOTTOM" ),
                                    wxString::FromUTF8( coverlay.id ) ),
                  wxS( "DIELCOVERLAY" ), coverlay.top ? wxS( "TOP" ) : wxS( "BOTTOM" ) );
    }

    for( const BOARD_STRUCTURE_STIFFENER& stiffener : structure.stiffeners )
    {
        const wxString side = stiffener.top ? wxS( "TOP" ) : wxS( "BOTTOM" );

        if( stiffener.adhesive_thickness_nm > 0 )
        {
            addLayer( "stiffener-adhesive/" + stiffener.id,
                      wxString::Format( wxS( "STIFFENER_ADHESIVE_%s_%s" ), side, wxString::FromUTF8( stiffener.id ) ),
                      wxS( "DIELADHV" ), side );
        }

        addLayer( "stiffener/" + stiffener.id,
                  wxString::Format( wxS( "STIFFENER_%s_%s" ), side, wxString::FromUTF8( stiffener.id ) ),
                  wxS( "STIFFENER" ), side );
    }

    for( const BOARD_STRUCTURE_FILM& film : structure.films )
    {
        const bool psa = film.kind == BOARD_STRUCTURE_FILM_KIND::PSA;
        const wxString side = film.top ? wxS( "TOP" ) : wxS( "BOTTOM" );

        addLayer( "film/" + film.id,
                  wxString::Format( wxS( "%s_%s_%s" ), psa ? wxS( "PSA" ) : wxS( "EMI_SHIELD" ), side,
                                    wxString::FromUTF8( film.id ) ),
                  psa ? wxS( "DIELADHV" ) : wxS( "CONDFILM" ), side );
    }
}


void PCB_IO_IPC2581::generateStructureStackups( wxXmlNode* aCadDataNode )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    // A stack row references either a board copper layer or a structure layer.
    struct ROW
    {
        wxString layer;
        int64_t  thickness = 0;
        int64_t  minThickness = 0;
        int64_t  maxThickness = 0;
        wxString spec;
    };

    auto stackRows = [&]( const BOARD_STRUCTURE_STACK& aStack, std::vector<ROW>& aRows ) -> bool
    {
        std::map<std::string, const BOARD_STRUCTURE_MATERIAL*> byId;

        for( const BOARD_STRUCTURE_MATERIAL& m : aStack.materials )
            byId[m.id] = &m;

        std::vector<std::pair<int64_t, const BOARD_STRUCTURE_STACK::LAYER_INSTANCE*>> ordered;

        for( const auto& layer : aStack.layers )
            ordered.emplace_back( layer.z_offset_nm, &layer );

        // Top of the board is the largest Z.
        std::stable_sort( ordered.begin(), ordered.end(),
                          []( const auto& a, const auto& b ) { return a.first > b.first; } );

        for( const auto& [z, layer] : ordered )
        {
            auto it = byId.find( layer->material_id );

            if( it == byId.end() )
                continue;

            const BOARD_STRUCTURE_MATERIAL& m = *it->second;
            ROW row;
            row.thickness = m.thickness_nm;
            row.minThickness = m.min_thickness_nm;
            row.maxThickness = m.max_thickness_nm;

            if( m.category == "copper" )
            {
                auto cu = m_layer_name_map.find( static_cast<PCB_LAYER_ID>( layer->global_copper_layer ) );

                if( cu == m_layer_name_map.end() )
                    return false;

                row.layer = cu->second;
            }
            else
            {
                auto key = aStack.id + "/" + m.id;
                row.layer = m_structure_layer_names[key];
                row.spec = m_structure_spec_names[key];
            }

            aRows.push_back( row );
        }

        return !aRows.empty();
    };

    auto writeStackup = [&]( const wxString& aName, const wxString& aComment, const std::vector<ROW>& aRows )
    {
        int64_t total = 0;
        int64_t plus = 0;
        int64_t minus = 0;

        for( const ROW& row : aRows )
        {
            total += row.thickness;

            if( row.maxThickness > row.thickness )
                plus += row.maxThickness - row.thickness;

            if( row.minThickness > 0 && row.minThickness < row.thickness )
                minus += row.thickness - row.minThickness;
        }

        wxXmlNode* stackupNode = appendNode( aCadDataNode, "Stackup" );
        addAttribute( stackupNode, "name", aName );
        addAttribute( stackupNode, "overallThickness", floatVal( m_scale * total ) );
        addAttribute( stackupNode, "tolPlus", floatVal( m_scale * plus ) );
        addAttribute( stackupNode, "tolMinus", floatVal( m_scale * minus ) );
        addAttribute( stackupNode, "whereMeasured", "LAMINATE" );
        addAttribute( stackupNode, "stackupStatus", "PROPOSED" );
        addAttribute( stackupNode, "comment", aComment );

        wxXmlNode* groupNode = appendNode( stackupNode, "StackupGroup" );
        addAttribute( groupNode, "name", genString( aName, "STACKUP_GROUP" ) );
        addAttribute( groupNode, "thickness", floatVal( m_scale * total ) );
        addAttribute( groupNode, "tolPlus", floatVal( m_scale * plus ) );
        addAttribute( groupNode, "tolMinus", floatVal( m_scale * minus ) );

        int sequence = 0;

        for( const ROW& row : aRows )
        {
            wxXmlNode* layerNode = appendNode( groupNode, "StackupLayer" );
            addAttribute( layerNode, "layerOrGroupRef", row.layer );
            addAttribute( layerNode, "thickness", floatVal( m_scale * row.thickness ) );
            addAttribute( layerNode, "tolPlus",
                          floatVal( m_scale * std::max<int64_t>( 0, row.maxThickness - row.thickness ) ) );
            addAttribute( layerNode, "tolMinus",
                          floatVal( m_scale * ( row.minThickness > 0
                                                        ? std::max<int64_t>( 0, row.thickness - row.minThickness )
                                                        : 0 ) ) );
            addAttribute( layerNode, "sequence", wxString::Format( "%d", sequence++ ) );

            if( !row.spec.IsEmpty() )
            {
                wxXmlNode* specRef = appendNode( layerNode, "SpecRef" );
                addAttribute( specRef, "id", row.spec );
            }
        }
    };

    auto sideRows = [&]( const std::string& aKey, int64_t aThickness, ROW& aRow )
    {
        aRow.layer = m_structure_layer_names[aKey];
        aRow.spec = m_structure_spec_names[aKey];
        aRow.thickness = aThickness;
    };

    // Coverlay that covers a region is laminated as part of that region's zone stack.
    auto coverlayRows = [&]( const BOARD_STRUCTURE_REGION& aRegion, bool aTop, std::vector<ROW>& aRows )
    {
        SHAPE_POLY_SET regionShape = toPolySet( aRegion.shape );

        for( const BOARD_STRUCTURE_COVERLAY& coverlay : structure.coverlays )
        {
            if( coverlay.top != aTop )
                continue;

            SHAPE_POLY_SET overlap = toPolySet( coverlay.coverage );
            overlap.BooleanIntersection( regionShape );

            if( overlap.IsEmpty() || std::abs( overlap.Area() ) <= 1.0 )
                continue;

            ROW row;
            sideRows( "coverlay/" + coverlay.id, coverlay.thickness_nm + coverlay.adhesive_thickness_nm, row );
            aRows.push_back( row );
        }
    };

    for( const BOARD_STRUCTURE_REGION& region : structure.regions )
    {
        const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( region );
        std::vector<ROW> core;

        if( !stack || !stackRows( *stack, core ) )
            continue;

        std::vector<ROW> rows;
        coverlayRows( region, true, rows );
        rows.insert( rows.end(), core.begin(), core.end() );
        coverlayRows( region, false, rows );

        const wxString name = genString( wxString::FromUTF8( "ZONE_" + region.name ), "STACKUP" );
        m_structure_layer_names["zone-stackup/" + region.id] = name;
        writeStackup( name,
                      wxString::Format( wxS( "%s sub-stack %s for zone %s" ),
                                        stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? wxS( "Flex" )
                                                                                        : wxS( "Rigid" ),
                                        wxString::FromUTF8( stack->name ), wxString::FromUTF8( region.name ) ),
                      rows );

        for( const BOARD_STRUCTURE_STIFFENER& stiffener : structure.stiffeners )
        {
            if( stiffener.region_id != region.id )
                continue;

            std::vector<ROW> stiffened;
            ROW adhesive, plate;
            sideRows( "stiffener/" + stiffener.id, stiffener.thickness_nm, plate );
            plate.minThickness = stiffener.min_thickness_nm;
            plate.maxThickness = stiffener.max_thickness_nm;

            if( stiffener.adhesive_thickness_nm > 0 )
                sideRows( "stiffener-adhesive/" + stiffener.id, stiffener.adhesive_thickness_nm, adhesive );

            if( stiffener.top )
            {
                stiffened.push_back( plate );

                if( !adhesive.layer.IsEmpty() )
                    stiffened.push_back( adhesive );
            }

            stiffened.insert( stiffened.end(), rows.begin(), rows.end() );

            if( !stiffener.top )
            {
                if( !adhesive.layer.IsEmpty() )
                    stiffened.push_back( adhesive );

                stiffened.push_back( plate );
            }

            const wxString stiffName =
                    genString( wxString::FromUTF8( "ZONE_" + region.name + "_STIFFENED_" + stiffener.id ), "STACKUP" );
            m_structure_layer_names["stiffener-stackup/" + stiffener.id] = stiffName;
            writeStackup( stiffName,
                          wxString::Format( wxS( "Stiffened zone: %s %s mm %s stiffener over %s" ),
                                            wxString::FromUTF8( stiffener.material ),
                                            wxString::FromCDouble( stiffener.thickness_nm * 1e-6, 3 ),
                                            stiffener.top ? wxS( "top" ) : wxS( "bottom" ),
                                            wxString::FromUTF8( stack->name ) ),
                          stiffened );
        }
    }
}


void PCB_IO_IPC2581::generateStructureFeatures( wxXmlNode* aStepNode )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    auto addFeatures = [&]( const std::string& aKey, const SHAPE_POLY_SET& aShape )
    {
        auto it = m_structure_layer_names.find( aKey );

        if( it == m_structure_layer_names.end() || aShape.IsEmpty() )
            return;

        wxXmlNode* layerNode = appendNode( aStepNode, "LayerFeature" );
        addAttribute( layerNode, "layerRef", it->second );
        wxXmlNode* setNode = appendNode( layerNode, "Set" );

        for( int ii = 0; ii < aShape.OutlineCount(); ++ii )
        {
            wxXmlNode* featuresNode = appendNode( setNode, "Features" );

            if( !addContourNode( featuresNode, aShape, ii ) )
            {
                setNode->RemoveChild( featuresNode );
                deleteNode( featuresNode );
            }
        }

        if( !setNode->GetChildren() )
        {
            aStepNode->RemoveChild( layerNode );
            deleteNode( layerNode );
        }
    };

    for( const BOARD_STRUCTURE_COVERLAY& coverlay : structure.coverlays )
    {
        // Coverlay material with the pad openings removed (the openings are
        // drilled/punched/laser-cut in the film before lamination).
        SHAPE_POLY_SET shape = toPolySet( coverlay.coverage );

        for( const BOARD_STRUCTURE_POLYGON& opening : coverlay.openings )
            shape.BooleanSubtract( toPolySet( opening ) );

        addFeatures( "coverlay/" + coverlay.id, shape );
    }

    for( const BOARD_STRUCTURE_STIFFENER& stiffener : structure.stiffeners )
    {
        SHAPE_POLY_SET shape = toPolySet( stiffener.shape );
        addFeatures( "stiffener/" + stiffener.id, shape );

        if( stiffener.adhesive_thickness_nm > 0 )
            addFeatures( "stiffener-adhesive/" + stiffener.id, shape );
    }

    for( const BOARD_STRUCTURE_FILM& film : structure.films )
        addFeatures( "film/" + film.id, toPolySet( film.shape ) );
}


void PCB_IO_IPC2581::generateStructureZones( wxXmlNode* aStepNode )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    std::vector<const BOARD_STRUCTURE_BEND*> bends;

    for( const BOARD_STRUCTURE_BEND& bend : structure.bends )
        bends.push_back( &bend );

    std::stable_sort( bends.begin(), bends.end(),
                      []( const auto* a, const auto* b ) { return a->sequence < b->sequence; } );

    for( const BOARD_STRUCTURE_BEND* bend : bends )
    {
        BOARD_STRUCTURE_POLYGON strip;

        if( bend->angle_degrees == 0.0 || !structure.BendStrip( *bend, strip ) )
            continue;

        const double thickness = structure.BendStackThicknessMm( *bend );

        wxXmlNode* bendNode = appendNode( aStepNode, "BendArea" );
        addAttribute( bendNode, "name", genString( wxString::FromUTF8( bend->id ), "BEND" ) );
        addAttribute( bendNode, "sequenceNumber", wxString::Format( "%d", bend->sequence ) );
        addAttribute( bendNode, "comment",
                      wxString::Format( wxS( "signed angle %s deg; neutral-axis bend allowance %s mm; "
                                             "moving side %s" ),
                                        wxString::FromCDouble( bend->angle_degrees, 2 ),
                                        wxString::FromCDouble( BOARD_STRUCTURE::BendStripLengthMm( *bend, thickness ), 4 ),
                                        bend->moving_side_left ? wxS( "left" ) : wxS( "right" ) ) );

        wxXmlNode* circular = appendNode( bendNode, "CircularBend" );
        // A positive angle curls the moving side towards the top surface, so
        // the top surface is on the inside of the bend.
        addAttribute( circular, "innerSide", bend->angle_degrees > 0.0 ? "TOP" : "BOTTOM" );
        addAttribute( circular, "innerRadius", floatVal( m_scale * pcbIUScale.mmToIU( bend->inner_radius_mm ) ) );
        addAttribute( circular, "innerAngle", angleValue( bend->angle_degrees ) );

        wxXmlNode* line = appendNode( circular, "BendLine" );
        addXY( line, bend->start, "startX", "startY" );
        addXY( line, bend->end, "endX", "endY" );
        addLineDesc( line, pcbIUScale.mmToIU( 0.1 ), LINE_STYLE::DASHDOT );

        wxXmlNode* outlineNode = appendNode( bendNode, "Outline" );
        SHAPE_LINE_CHAIN chain;

        for( const VECTOR2I& pt : strip.outline )
            chain.Append( pt );

        chain.SetClosed( true );
        addPolygonNode( outlineNode, chain, FILL_T::NO_FILL, 0 );
        addLineDesc( outlineNode, pcbIUScale.mmToIU( 0.05 ), LINE_STYLE::SOLID );
    }

    auto addZone = [&]( const wxString& aName, const wxString& aStackup, const wxString& aComment,
                        const BOARD_STRUCTURE_POLYGON& aShape )
    {
        SHAPE_POLY_SET shape = toPolySet( aShape );

        if( shape.IsEmpty() || aStackup.IsEmpty() )
            return;

        wxXmlNode* zoneNode = appendNode( aStepNode, "StackupZone" );
        addAttribute( zoneNode, "name", aName );
        addAttribute( zoneNode, "stackupRef", aStackup );
        addAttribute( zoneNode, "comment", aComment );

        wxXmlNode* profileNode = appendNode( zoneNode, "Profile" );

        if( !addPolygonNode( profileNode, shape.Outline( 0 ) ) )
        {
            aStepNode->RemoveChild( zoneNode );
            deleteNode( zoneNode );
            return;
        }

        addPolygonCutouts( profileNode, shape.Polygon( 0 ) );
    };

    for( const BOARD_STRUCTURE_REGION& region : structure.regions )
    {
        const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( region );

        addZone( genString( wxString::FromUTF8( region.name.empty() ? region.id : region.name ), "ZONE" ),
                 m_structure_layer_names["zone-stackup/" + region.id],
                 wxString::Format( wxS( "%s region" ), stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX
                                                               ? wxS( "Flex" )
                                                               : wxS( "Rigid" ) ),
                 region.shape );
    }

    for( const BOARD_STRUCTURE_STIFFENER& stiffener : structure.stiffeners )
    {
        addZone( genString( wxString::FromUTF8( "STIFFENED_" + stiffener.id ), "ZONE" ),
                 m_structure_layer_names["stiffener-stackup/" + stiffener.id],
                 wxString::Format( wxS( "Stiffener %s (%s)" ), wxString::FromUTF8( stiffener.id ),
                                   wxString::FromUTF8( stiffener.role ) ),
                 stiffener.shape );
    }
}
