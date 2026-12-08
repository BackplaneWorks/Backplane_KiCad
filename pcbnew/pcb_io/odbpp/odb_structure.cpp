/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * ODB++ 8.1 export of the fork's rigid-flex construction (BOARD_STRUCTURE).
 *
 * Matrix rows follow the "Layer Subtypes to Support Flex/Rigid Flex
 * Manufacturing" table of the ODB++ Design Format Specification 8.1:
 *   COVERLAY   (base SOLDER_MASK) - clearances (openings) of the coverlay,
 *   STIFFENER  (base MASK)        - stiffener material areas,
 *   PSA        (base MASK)        - pressure sensitive adhesive areas,
 *   BEND_AREA / FLEX_AREA / RIGID_AREA (base MASK) - board areas.
 * EMI shielding film has no subtype and is written as a plain MASK layer.
 * The optional steps/<step>/zones file ("Matrix Broken Into Sections")
 * lists, for every board region, the matrix layers present in that region
 * and its outline surface.
 */
#include "odb_entity.h"
#include "odb_feature.h"
#include "odb_util.h"
#include "pcb_io_odbpp.h"

#include <board.h>
#include <board_structure.h>
#include <board_stackup_manager/board_stackup.h>
#include <geometry/shape_poly_set.h>

#include <algorithm>
#include <set>
#include <sstream>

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


bool overlaps( const BOARD_STRUCTURE_POLYGON& aA, const BOARD_STRUCTURE_POLYGON& aB )
{
    SHAPE_POLY_SET a = toPolySet( aA );
    a.BooleanIntersection( toPolySet( aB ) );
    return !a.IsEmpty() && std::abs( a.Area() ) > 1.0;
}


/// Polygons that make up one structure layer, keyed by ODB_LAYER_NAME::m_structureKey.
SHAPE_POLY_SET structureShapes( const BOARD_STRUCTURE& aStructure, const std::string& aKey )
{
    SHAPE_POLY_SET result;
    const bool     top = aKey.ends_with( ":top" );

    if( aKey.starts_with( "coverlay:" ) )
    {
        // Solder-mask semantics: features are the clearances in the film.
        for( const auto& c : aStructure.coverlays )
            if( c.top == top )
                for( const auto& opening : c.openings )
                    result.BooleanAdd( toPolySet( opening ) );
    }
    else if( aKey.starts_with( "stiffener:" ) )
    {
        for( const auto& s : aStructure.stiffeners )
            if( s.top == top )
                result.BooleanAdd( toPolySet( s.shape ) );
    }
    else if( aKey.starts_with( "psa:" ) || aKey.starts_with( "emi:" ) )
    {
        const BOARD_STRUCTURE_FILM_KIND kind = aKey.starts_with( "psa:" ) ? BOARD_STRUCTURE_FILM_KIND::PSA
                                                                         : BOARD_STRUCTURE_FILM_KIND::EMI_SHIELD;

        for( const auto& f : aStructure.films )
            if( f.kind == kind && f.top == top )
                result.BooleanAdd( toPolySet( f.shape ) );
    }
    else if( aKey == "area:flex" || aKey == "area:rigid" )
    {
        const bool flex = aKey == "area:flex";

        for( const auto& r : aStructure.regions )
        {
            const BOARD_STRUCTURE_STACK* stack = aStructure.StackForRegion( r );

            if( stack && ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ) == flex )
                result.BooleanAdd( toPolySet( r.shape ) );
        }
    }
    else if( aKey == "area:bend" )
    {
        for( const auto& b : aStructure.bends )
        {
            BOARD_STRUCTURE_POLYGON strip;

            if( b.angle_degrees != 0.0 && aStructure.BendStrip( b, strip ) )
                result.BooleanAdd( toPolySet( strip ) );
        }
    }

    return result;
}
} // namespace


void ODB_MATRIX_ENTITY::AddStructureMatrixLayers( bool aTop )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    if( structure.Empty() )
        return;

    const char* side = aTop ? "top" : "bottom";

    auto add = [&]( const std::string& aKind, const wxString& aName, ODB_TYPE aType,
                    std::optional<ODB_SUBTYPE> aSubtype )
    {
        MATRIX_LAYER matrix( m_row++, aName );
        matrix.m_context = ODB_CONTEXT::BOARD;
        matrix.m_type = aType;
        matrix.m_polarity = ODB_POLARITY::POSITIVE;
        matrix.m_addType = aSubtype;
        matrix.m_info.m_role = ODB_LAYER_ROLE::STRUCTURE;
        matrix.m_info.m_structureKey = aKind + ":" + side;
        m_matrixLayers.push_back( matrix );
    };

    auto hasSide = [&]( const auto& aItems, auto&& aPredicate )
    {
        return std::any_of( aItems.begin(), aItems.end(), aPredicate );
    };

    const bool coverlay = hasSide( structure.coverlays, [&]( const auto& c ) { return c.top == aTop; } );
    const bool stiffener = hasSide( structure.stiffeners, [&]( const auto& s ) { return s.top == aTop; } );
    const bool psa = hasSide( structure.films, [&]( const auto& f )
                              { return f.top == aTop && f.kind == BOARD_STRUCTURE_FILM_KIND::PSA; } );
    const bool emi = hasSide( structure.films, [&]( const auto& f )
                              { return f.top == aTop && f.kind == BOARD_STRUCTURE_FILM_KIND::EMI_SHIELD; } );

    // Rows are in physical order: outermost first on the top side and last on
    // the bottom side.
    struct ROW
    {
        bool                       present;
        std::string                kind;
        wxString                   name;
        ODB_TYPE                   type;
        std::optional<ODB_SUBTYPE> subtype;
    };

    std::vector<ROW> rows = {
        { stiffener, "stiffener", aTop ? wxS( "stiffener_top" ) : wxS( "stiffener_bot" ), ODB_TYPE::MASK,
          ODB_SUBTYPE::STIFFENER },
        { psa, "psa", aTop ? wxS( "psa_top" ) : wxS( "psa_bot" ), ODB_TYPE::MASK, ODB_SUBTYPE::PSA },
        { emi, "emi", aTop ? wxS( "emi_shield_top" ) : wxS( "emi_shield_bot" ), ODB_TYPE::MASK, std::nullopt },
        { coverlay, "coverlay", aTop ? wxS( "coverlay_top" ) : wxS( "coverlay_bot" ), ODB_TYPE::SOLDER_MASK,
          ODB_SUBTYPE::COVERLAY },
    };

    if( !aTop )
        std::reverse( rows.begin(), rows.end() );

    for( const ROW& row : rows )
    {
        if( row.present )
            add( row.kind, row.name, row.type, row.subtype );
    }
}


void ODB_MATRIX_ENTITY::AddStructureAreaLayers()
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    if( structure.Empty() || structure.regions.empty() )
        return;

    auto add = [&]( const std::string& aKey, const wxString& aName, ODB_SUBTYPE aSubtype )
    {
        MATRIX_LAYER matrix( m_row++, aName );
        matrix.m_context = ODB_CONTEXT::BOARD;
        matrix.m_type = ODB_TYPE::MASK;
        matrix.m_polarity = ODB_POLARITY::POSITIVE;
        matrix.m_addType = aSubtype;
        matrix.m_info.m_role = ODB_LAYER_ROLE::STRUCTURE;
        matrix.m_info.m_structureKey = aKey;
        m_matrixLayers.push_back( matrix );
    };

    bool flex = false;
    bool rigid = false;

    for( const auto& region : structure.regions )
    {
        if( const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( region ) )
            ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? flex : rigid ) = true;
    }

    if( rigid )
        add( "area:rigid", wxS( "rigid_area" ), ODB_SUBTYPE::RIGID_AREA );

    if( flex )
        add( "area:flex", wxS( "flex_area" ), ODB_SUBTYPE::FLEX_AREA );

    if( !structure.bends.empty() )
        add( "area:bend", wxS( "bend_area" ), ODB_SUBTYPE::BEND_AREA );
}


void ODB_LAYER_ENTITY::InitStructureData()
{
    SHAPE_POLY_SET shapes = structureShapes( m_board->GetBoardStructure(), m_layer.m_structureKey );
    shapes.Simplify();

    for( int ii = 0; ii < shapes.OutlineCount(); ++ii )
        m_featuresMgr->AddContour( shapes, ii );
}


void ODB_STEP_ENTITY::GenerateZonesFile( ODB_TREE_WRITER& writer )
{
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();

    if( structure.regions.empty() )
        return;

    std::map<PCB_LAYER_ID, uint32_t> copperUids;
    std::map<std::string, uint32_t>  structureUids;

    // Dielectric matrix rows with the copper layers directly above and below
    // them, so a zone can list the dielectrics between its own copper layers
    // (LYR takes matrix layer UIDs, dielectrics included).
    struct DIELECTRIC_ROW
    {
        uint32_t     uid;
        PCB_LAYER_ID above;
        PCB_LAYER_ID below;
    };
    std::vector<DIELECTRIC_ROW> dielectrics;
    PCB_LAYER_ID                lastCopper = UNDEFINED_LAYER;

    for( const ODB_LAYER_NAME& layer : m_plugin->GetLayerNameList() )
    {
        if( layer.m_role == ODB_LAYER_ROLE::STRUCTURE )
        {
            structureUids[layer.m_structureKey] = layer.m_uid;
        }
        else if( layer.m_role == ODB_LAYER_ROLE::BOARD_LAYER && IsCopperLayer( layer.m_layer ) )
        {
            copperUids[layer.m_layer] = layer.m_uid;

            for( DIELECTRIC_ROW& row : dielectrics )
            {
                if( row.below == UNDEFINED_LAYER )
                    row.below = layer.m_layer;
            }

            lastCopper = layer.m_layer;
        }
        else if( layer.m_stackupItem && layer.m_stackupItem->GetType() == BS_ITEM_TYPE_DIELECTRIC )
        {
            dielectrics.push_back( { layer.m_uid, lastCopper, UNDEFINED_LAYER } );
        }
    }

    const ODB_FORMAT& format = m_plugin->GetFormat();
    auto              fileproxy = writer.CreateFileProxy( "zones" );
    std::ostream&     ost = fileproxy.GetStream();

    ost << "UNITS=" << format.m_unitsStr << std::endl;
    ost << "ID=" << m_plugin->NewUid() << std::endl;

    for( const BOARD_STRUCTURE_REGION& region : structure.regions )
    {
        const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( region );
        SHAPE_POLY_SET               shape = toPolySet( region.shape );

        if( !stack || shape.IsEmpty() )
            continue;

        std::vector<uint32_t> uids;

        auto addKey = [&]( const std::string& aKey )
        {
            if( auto it = structureUids.find( aKey ); it != structureUids.end() )
                uids.push_back( it->second );
        };

        for( int cu : stack->copper_layers )
        {
            if( auto it = copperUids.find( static_cast<PCB_LAYER_ID>( cu ) ); it != copperUids.end() )
                uids.push_back( it->second );
        }

        const std::set<int> regionCopper( stack->copper_layers.begin(), stack->copper_layers.end() );

        for( const DIELECTRIC_ROW& row : dielectrics )
        {
            if( regionCopper.count( row.above ) && regionCopper.count( row.below ) )
                uids.push_back( row.uid );
        }

        for( bool top : { true, false } )
        {
            const char* side = top ? ":top" : ":bottom";

            for( const auto& c : structure.coverlays )
            {
                if( c.top == top && overlaps( c.coverage, region.shape ) )
                {
                    addKey( std::string( "coverlay" ) + side );
                    break;
                }
            }

            for( const auto& s : structure.stiffeners )
            {
                if( s.top == top && s.region_id == region.id )
                {
                    addKey( std::string( "stiffener" ) + side );
                    break;
                }
            }

            for( const auto& f : structure.films )
            {
                if( f.top == top && f.region_id == region.id )
                    addKey( std::string( f.kind == BOARD_STRUCTURE_FILM_KIND::PSA ? "psa" : "emi" ) + side );
            }
        }

        addKey( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? "area:flex" : "area:rigid" );

        std::sort( uids.begin(), uids.end() );
        uids.erase( std::unique( uids.begin(), uids.end() ), uids.end() );

        if( uids.empty() )
            continue;

        ost << "#" << std::endl;
        ost << "# " << ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? "Flex" : "Rigid" ) << " zone, sub-stack "
            << ODB::GenLegalEntityName( wxString::FromUTF8( stack->name ) ).ToStdString() << std::endl;
        ost << "#" << std::endl;
        ost << "ZONE "
            << ODB::GenLegalEntityName( wxString::FromUTF8( region.name.empty() ? region.id : region.name ) )
                       .ToStdString()
            << ";UID=" << m_plugin->NewUid() << std::endl;
        ost << "LYR";

        for( uint32_t uid : uids )
            ost << " " << uid;

        ost << std::endl;

        for( int ii = 0; ii < shape.OutlineCount(); ++ii )
        {
            ODB_SURFACE_DATA surface( shape.Polygon( ii ) );
            surface.AddPolygonHoles( shape.Polygon( ii ) );
            ost << "S P 0;;ID=" << m_plugin->NewUid() << std::endl;
            surface.WriteData( ost, format );
            ost << "SE" << std::endl;
        }
    }
}
