/* SPDX-License-Identifier: GPL-3.0-or-later */
/*
 * Rigid-flex construction DRC.
 *
 * Checks the companion BOARD_STRUCTURE against the native artwork:
 *  - DRCE_FLEX_STRUCTURE: invalid construction, region overlap/gaps, copper
 *    on a layer its region's sub-stack does not carry, bend strips outside
 *    their flex region or overlapping.
 *  - DRCE_FLEX_BEND_KEEPOUT: vias, pads, holes and courtyards in a bend
 *    strip grown by the bend keepout.
 *  - DRCE_FLEX_TRANSITION_KEEPOUT: pads and vias within the transition
 *    keepout of a rigid/flex boundary.
 *  - DRCE_FLEX_BEND_CROSSING_ANGLE: tracks crossing a bend strip at less than
 *    the minimum angle to the bend line (perpendicular is 90 degrees).
 *  - DRCE_FLEX_STACKED_COPPER: overlapping tracks on adjacent copper layers
 *    of a flex sub-stack inside a bend strip (I-beam stiffening).
 *  - DRCE_FLEX_COVERLAY_OPENING: outer-layer pads covered by coverlay film or
 *    with less than the opening margin.
 *  - DRCE_FLEX_STIFFENER_CLEARANCE: stiffeners outside their region or
 *    closer than the clearance to a bend strip.
 *  - DRCE_FLEX_MISSING_TEARDROP: track-to-pad/via junctions in flex regions
 *    without teardrops.
 * Limits come from BOARD_STRUCTURE::rules.
 */
#include <board.h>
#include <drc/board_structure_checks.h>
#include <board_structure.h>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <drc/drc_test_provider.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_track.h>
#include <zone.h>
#include <geometry/shape_poly_set.h>
#include <geometry/eda_angle.h>
#include <base_units.h>
#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace
{
SHAPE_POLY_SET polygon( const BOARD_STRUCTURE_POLYGON& shape )
{
    SHAPE_POLY_SET result;
    if( shape.outline.size() < 3 ) return result;
    SHAPE_LINE_CHAIN chain;
    for( const auto& p : shape.outline ) chain.Append( p );
    chain.SetClosed( true );
    result.AddOutline( chain );
    for( const auto& hole : shape.holes )
    {
        SHAPE_LINE_CHAIN inner;
        for( const auto& p : hole ) inner.Append( p );
        inner.SetClosed( true );
        result.AddHole( inner, 0 );
    }
    return result;
}

bool positiveArea( SHAPE_POLY_SET shape ) { return !shape.IsEmpty() && std::abs( shape.Area() ) > 1.0; }

SHAPE_POLY_SET intersect( const SHAPE_POLY_SET& a, const SHAPE_POLY_SET& b )
{
    SHAPE_POLY_SET result = a;
    result.BooleanIntersection( b );
    return result;
}

SHAPE_POLY_SET inflated( const SHAPE_POLY_SET& a, int amount )
{
    SHAPE_POLY_SET result = a;
    if( amount > 0 )
        result.Inflate( amount, CORNER_STRATEGY::ROUND_ALL_CORNERS, ARC_HIGH_DEF );
    return result;
}

VECTOR2I anchor( const SHAPE_POLY_SET& shape, const VECTOR2I& fallback )
{
    if( shape.OutlineCount() == 0 )
        return fallback;
    return shape.BBox().Centre();
}

wxString mm( double aMm ) { return wxString::FromCDouble( aMm, 2 ); }
}

class DRC_TEST_PROVIDER_BOARD_STRUCTURE : public DRC_TEST_PROVIDER
{
public:
    const wxString GetName() const override { return wxS( "board_structure" ); }
    bool Run() override;

private:
    void report( int code, const wxString& message, const VECTOR2I& position, BOARD_ITEM* a = nullptr,
                 BOARD_ITEM* b = nullptr, PCB_LAYER_ID layer = UNDEFINED_LAYER )
    {
        if( m_drcEngine->IsErrorLimitExceeded( code ) )
            return;
        auto item = DRC_ITEM::Create( code );
        item->SetErrorDetail( wxS( "(" ) + message + wxS( ")" ) );
        if( a && b ) item->SetItems( a, b );
        else if( a ) item->SetItems( a );
        if( layer == UNDEFINED_LAYER && a ) layer = a->GetLayer();
        reportViolation( item, position, layer );
    }
};

bool DRC_TEST_PROVIDER_BOARD_STRUCTURE::Run()
{
    BOARD* board = m_drcEngine->GetBoard();
    const BOARD_STRUCTURE& structure = board->GetBoardStructure();
    if( structure.Empty() ) return true;
    if( !reportPhase( _( "Checking flex and rigid-flex structure..." ) ) ) return false;

    CheckBoardStructure( board,
            [this]( int aCode, const wxString& aMessage, const VECTOR2I& aPosition,
                    BOARD_ITEM* aFirst, BOARD_ITEM* aSecond, PCB_LAYER_ID aLayer )
            {
                report( aCode, aMessage, aPosition, aFirst, aSecond, aLayer );
            } );
    return !m_drcEngine->IsCancelled();
}

void CheckBoardStructure( BOARD* board, const STRUCTURE_REPORTER& aReport )
{
    const BOARD_STRUCTURE& structure = board->GetBoardStructure();
    if( structure.Empty() )
        return;

    auto report = [&]( int code, const wxString& message, const VECTOR2I& position,
                       BOARD_ITEM* a = nullptr, BOARD_ITEM* b = nullptr, PCB_LAYER_ID layer = UNDEFINED_LAYER )
    {
        aReport( code, message, position, a, b, layer == UNDEFINED_LAYER && a ? a->GetLayer() : layer );
    };

    const BOARD_STRUCTURE_RULES& rules = structure.rules;
    const auto validation = structure.Validate();
    for( const auto& error : validation.errors )
        report( DRCE_FLEX_STRUCTURE, wxString::FromUTF8( error ), {} );
    if( !validation.IsValid() ) return;

    const LSET enabledCopper = board->GetEnabledLayers() & LSET::AllCuMask();

    // ---- Regions and regional copper domains -------------------------------------------
    SHAPE_POLY_SET allRegions, flexArea, rigidArea;
    std::map<int, SHAPE_POLY_SET> copperDomains;
    std::map<std::string, SHAPE_POLY_SET> regions;
    for( const auto& region : structure.regions )
    {
        SHAPE_POLY_SET shape = polygon( region.shape );
        if( positiveArea( intersect( shape, allRegions ) ) )
            report( DRCE_FLEX_STRUCTURE, wxString::Format( _( "region %s overlaps another region" ),
                                                           wxString::FromUTF8( region.name ) ),
                    region.shape.outline.front() );
        allRegions.BooleanAdd( shape );
        regions[region.id] = shape;
        if( const auto* stack = structure.StackForRegion( region ) )
        {
            for( int layer : stack->copper_layers ) copperDomains[layer].BooleanAdd( shape );
            ( stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX ? flexArea : rigidArea ).BooleanAdd( shape );
        }
    }
    SHAPE_POLY_SET outline;
    if( board->GetBoardPolygonOutlines( outline, false ) )
    {
        SHAPE_POLY_SET difference = allRegions;
        difference.BooleanXor( outline );
        if( positiveArea( difference ) )
            report( DRCE_FLEX_STRUCTURE, _( "regions must cover the board outline without gaps or excess" ),
                    difference.Outline( 0 ).CPoint( 0 ) );
    }

    // Copper must lie within regions whose sub-stack carries that layer.
    auto checkCopper = [&]( BOARD_ITEM* item )
    {
        for( PCB_LAYER_ID layer : LSET( item->GetLayerSet() & enabledCopper ).Seq() )
        {
            SHAPE_POLY_SET shape;
            item->TransformShapeToPolygon( shape, layer, 0, ARC_HIGH_DEF, ERROR_OUTSIDE );
            shape.BooleanSubtract( copperDomains[layer] );
            if( positiveArea( shape ) )
                report( DRCE_FLEX_STRUCTURE, wxString::Format( _( "copper on %s outside the regions that carry it" ),
                                                               board->GetLayerName( layer ) ),
                        item->GetPosition(), item, nullptr, layer );
        }
    };
    for( PCB_TRACK* track : board->Tracks() )
    {
        if( track->Type() == PCB_VIA_T )
        {
            PCB_VIA* via = static_cast<PCB_VIA*>( track );
            if( const BOARD_STRUCTURE_REGION* region = structure.RegionAt( via->GetPosition() ) )
            {
                if( const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( *region ) )
                {
                    LSET stackCopper;
                    for( int layer : stack->copper_layers )
                    {
                        if( IsCopperLayer( layer ) )
                            stackCopper.set( static_cast<PCB_LAYER_ID>( layer ) );
                    }
                    stackCopper &= enabledCopper;

                    const LSET viaCopper = via->GetLayerSet() & enabledCopper;
                    if( ( viaCopper & ~stackCopper ).any() )
                    {
                        report( DRCE_FLEX_STRUCTURE,
                                wxString::Format( _( "via span %s-%s is not carried by region '%s' (sub-stack '%s')" ),
                                                  board->GetLayerName( via->TopLayer() ),
                                                  board->GetLayerName( via->BottomLayer() ),
                                                  wxString::FromUTF8( region->name ),
                                                  wxString::FromUTF8( stack->name ) ),
                                via->GetPosition(), via, nullptr, via->TopLayer() );
                        continue;
                    }
                }
            }
        }
        checkCopper( track );
    }
    for( FOOTPRINT* fp : board->Footprints() ) for( PAD* pad : fp->Pads() ) checkCopper( pad );
    for( ZONE* zone : board->Zones() )
    {
        if( zone->GetIsRuleArea() ) continue;
        for( PCB_LAYER_ID layer : LSET( zone->GetLayerSet() & LSET::AllCuMask() ).Seq() )
        {
            const auto filled = zone->GetFilledPolysList( layer );
            if( !filled ) continue;
            SHAPE_POLY_SET excess = *filled;
            excess.BooleanSubtract( copperDomains[layer] );
            if( positiveArea( excess ) )
                report( DRCE_FLEX_STRUCTURE, _( "zone fill exceeds its regional copper extent; refill zones" ),
                        zone->GetPosition(), zone, nullptr, layer );
        }
    }

    // ---- Bend strips -----------------------------------------------------------------------
    struct STRIP
    {
        const BOARD_STRUCTURE_BEND* bend;
        SHAPE_POLY_SET              shape;
        SHAPE_POLY_SET              keepout;
    };
    std::vector<STRIP> strips;
    const int bendKeepout = pcbIUScale.mmToIU( rules.bend_keepout_mm );
    for( const auto& bend : structure.bends )
    {
        BOARD_STRUCTURE_POLYGON quad;
        if( !structure.BendStrip( bend, quad ) ) continue;
        STRIP strip{ &bend, polygon( quad ), {} };
        strip.keepout = inflated( strip.shape, bendKeepout );
        SHAPE_POLY_SET excess = strip.shape;
        excess.BooleanSubtract( regions[bend.region_id] );
        if( positiveArea( excess ) )
            report( DRCE_FLEX_STRUCTURE, wxString::Format( _( "bend %s strip extends outside its flex region" ),
                                                           wxString::FromUTF8( bend.id ) ), bend.start );
        for( const auto& other : strips )
            if( positiveArea( intersect( strip.shape, other.shape ) ) )
                report( DRCE_FLEX_STRUCTURE, wxString::Format( _( "bend strips %s and %s overlap" ),
                                                               wxString::FromUTF8( bend.id ),
                                                               wxString::FromUTF8( other.bend->id ) ), bend.start );
        strips.push_back( std::move( strip ) );
    }

    // ---- Bend keepout: vias, pads, holes, courtyards ----------------------------------------
    auto itemShape = [&]( BOARD_ITEM* item )
    {
        SHAPE_POLY_SET shape;
        LSET layers = item->GetLayerSet() & enabledCopper;
        if( layers.none() )
            layers = item->GetLayerSet();
        for( PCB_LAYER_ID layer : layers.Seq() )
            item->TransformShapeToPolygon( shape, layer, 0, ARC_HIGH_DEF, ERROR_OUTSIDE );
        if( item->HasHole() )
        {
            if( std::shared_ptr<SHAPE_SEGMENT> hole = item->GetEffectiveHoleShape() )
                hole->TransformToPolygon( shape, ARC_HIGH_DEF, ERROR_OUTSIDE );
        }
        shape.Simplify();
        return shape;
    };
    for( const STRIP& strip : strips )
    {
        const wxString bendName = wxString::FromUTF8( strip.bend->id );
        for( PCB_TRACK* track : board->Tracks() )
        {
            if( track->Type() != PCB_VIA_T ) continue;
            SHAPE_POLY_SET hit = intersect( itemShape( track ), strip.keepout );
            if( positiveArea( hit ) )
                report( DRCE_FLEX_BEND_KEEPOUT, wxString::Format( _( "via within %s mm of bend %s" ),
                                                                  mm( rules.bend_keepout_mm ), bendName ),
                        track->GetPosition(), track );
        }
        for( FOOTPRINT* fp : board->Footprints() )
        {
            bool padReported = false;
            for( PAD* pad : fp->Pads() )
            {
                if( positiveArea( intersect( itemShape( pad ), strip.keepout ) ) )
                {
                    report( DRCE_FLEX_BEND_KEEPOUT,
                            wxString::Format( _( "%s %s within %s mm of bend %s" ),
                                              pad->GetAttribute() == PAD_ATTRIB::NPTH ? _( "hole" ) : _( "pad" ),
                                              fp->GetReference() + wxS( "-" ) + pad->GetNumber(),
                                              mm( rules.bend_keepout_mm ), bendName ),
                            pad->GetPosition(), pad );
                    padReported = true;
                }
            }
            if( padReported ) continue;
            for( PCB_LAYER_ID side : { F_CrtYd, B_CrtYd } )
            {
                SHAPE_POLY_SET hit = intersect( fp->GetCourtyard( side ), strip.keepout );
                if( positiveArea( hit ) )
                {
                    report( DRCE_FLEX_BEND_KEEPOUT,
                            wxString::Format( _( "courtyard of %s within %s mm of bend %s" ), fp->GetReference(),
                                              mm( rules.bend_keepout_mm ), bendName ),
                            anchor( hit, fp->GetPosition() ), fp, nullptr, side );
                    break;
                }
            }
        }
    }

    // ---- Rigid-to-flex transition keepout --------------------------------------------------
    const int transition = pcbIUScale.mmToIU( rules.transition_keepout_mm );
    if( transition > 0 && !flexArea.IsEmpty() && !rigidArea.IsEmpty() )
    {
        SHAPE_POLY_SET zone = intersect( inflated( rigidArea, transition ), flexArea );
        zone.BooleanAdd( intersect( inflated( flexArea, transition ), rigidArea ) );
        if( !zone.IsEmpty() )
        {
            auto check = [&]( BOARD_ITEM* item, const wxString& what )
            {
                if( positiveArea( intersect( itemShape( item ), zone ) ) )
                    report( DRCE_FLEX_TRANSITION_KEEPOUT,
                            wxString::Format( _( "%s within %s mm of rigid-flex boundary" ), what,
                                              mm( rules.transition_keepout_mm ) ),
                            item->GetPosition(), item );
            };
            for( PCB_TRACK* track : board->Tracks() )
                if( track->Type() == PCB_VIA_T ) check( track, _( "via" ) );
            for( FOOTPRINT* fp : board->Footprints() )
                for( PAD* pad : fp->Pads() )
                    check( pad, wxString::Format( _( "pad %s-%s" ), fp->GetReference(), pad->GetNumber() ) );
        }
    }

    // ---- Track crossing angle and stacked copper in bend strips ----------------------------
    for( const STRIP& strip : strips )
    {
        const VECTOR2D axis( strip.bend->end - strip.bend->start );
        const double   stripWidth = BOARD_STRUCTURE::BendStripLengthMm( *strip.bend,
                                                                     structure.BendStackThicknessMm( *strip.bend ) )
                                  * pcbIUScale.IU_PER_MM;
        const double axisLength = axis.EuclideanNorm();
        if( axisLength <= 0 ) continue;
        std::map<PCB_LAYER_ID, std::vector<PCB_TRACK*>> inStrip;
        for( PCB_TRACK* track : board->Tracks() )
        {
            if( track->Type() == PCB_VIA_T || !IsCopperLayer( track->GetLayer() ) ) continue;
            SHAPE_POLY_SET shape;
            track->TransformShapeToPolygon( shape, track->GetLayer(), 0, ARC_HIGH_DEF, ERROR_OUTSIDE );
            SHAPE_POLY_SET hit = intersect( shape, strip.shape );
            if( !positiveArea( hit ) ) continue;
            inStrip[track->GetLayer()].push_back( track );

            const VECTOR2D dir( track->GetEnd() - track->GetStart() );
            const double length = dir.EuclideanNorm();
            if( length <= 0 ) continue;
            // Acute angle between the track and the bend line: 90 is a
            // perpendicular crossing, 0 runs along the bend.
            const double cosine = std::min( 1.0, std::abs( dir.x * axis.x + dir.y * axis.y ) / ( length * axisLength ) );
            const double toLine = std::acos( cosine ) * 180.0 / M_PI;
            if( track->Type() == PCB_ARC_T )
            {
                report( DRCE_FLEX_BEND_CROSSING_ANGLE,
                        wxString::Format( _( "arc track inside bend %s; cross bends with straight perpendicular "
                                             "segments" ), wxString::FromUTF8( strip.bend->id ) ),
                        anchor( hit, track->GetPosition() ), track );
            }
            else if( toLine + 1e-6 < rules.min_bend_crossing_angle_deg )
            {
                report( DRCE_FLEX_BEND_CROSSING_ANGLE,
                        wxString::Format( _( "track crosses bend %s at %s deg, minimum %s deg" ),
                                          wxString::FromUTF8( strip.bend->id ),
                                          wxString::FromCDouble( toLine, 1 ),
                                          wxString::FromCDouble( rules.min_bend_crossing_angle_deg, 1 ) ),
                        anchor( hit, track->GetPosition() ), track );
            }
        }

        if( !rules.check_stacked_copper ) continue;

        // Adjacent copper layers of the bend region's flex sub-stack, in Z order.
        const BOARD_STRUCTURE_STACK* stack = nullptr;
        for( const auto& region : structure.regions )
            if( region.id == strip.bend->region_id ) stack = structure.StackForRegion( region );
        if( !stack ) continue;
        std::vector<std::pair<int64_t, int>> copperZ;
        for( const auto& layer : stack->layers )
            if( layer.global_copper_layer >= 0 ) copperZ.emplace_back( layer.z_offset_nm, layer.global_copper_layer );
        std::sort( copperZ.begin(), copperZ.end() );
        for( size_t i = 1; i < copperZ.size(); ++i )
        {
            const PCB_LAYER_ID a = static_cast<PCB_LAYER_ID>( copperZ[i - 1].second );
            const PCB_LAYER_ID b = static_cast<PCB_LAYER_ID>( copperZ[i].second );
            for( PCB_TRACK* ta : inStrip[a] )
            {
                SHAPE_POLY_SET sa;
                ta->TransformShapeToPolygon( sa, a, 0, ARC_HIGH_DEF, ERROR_OUTSIDE );
                sa.BooleanIntersection( strip.shape );
                for( PCB_TRACK* tb : inStrip[b] )
                {
                    SHAPE_POLY_SET sb;
                    tb->TransformShapeToPolygon( sb, b, 0, ARC_HIGH_DEF, ERROR_OUTSIDE );
                    // Tracks merely crossing each other overlap in a small
                    // rhombus; an I-beam needs the copper to run stacked for
                    // a substantial part of the bend strip.
                    SHAPE_POLY_SET overlap = intersect( sa, sb );
                    const double stackedThreshold = 0.25 * std::max( ta->GetWidth(), tb->GetWidth() ) * stripWidth;
                    if( !overlap.IsEmpty() && std::abs( overlap.Area() ) > stackedThreshold )
                        report( DRCE_FLEX_STACKED_COPPER,
                                wxString::Format( _( "%s and %s tracks stacked in bend %s; stagger them" ),
                                                  board->GetLayerName( a ), board->GetLayerName( b ),
                                                  wxString::FromUTF8( strip.bend->id ) ),
                                anchor( overlap, ta->GetPosition() ), ta, tb, a );
                }
            }
        }
    }

    // ---- Coverlay openings ------------------------------------------------------------------
    const int openingMargin = pcbIUScale.mmToIU( rules.coverlay_opening_margin_mm );
    for( const auto& coverlay : structure.coverlays )
    {
        SHAPE_POLY_SET film = polygon( coverlay.coverage );
        for( const auto& opening : coverlay.openings )
            film.BooleanSubtract( polygon( opening ) );
        // The coverlay faces the outermost copper of its region's sub-stack on
        // that side (In1.Cu on an inner-layer flex core, F.Cu on a flex-only board).
        PCB_LAYER_ID copper = coverlay.top ? F_Cu : B_Cu;
        for( const auto& region : structure.regions )
        {
            if( region.id != coverlay.region_id )
                continue;
            if( const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( region ) )
            {
                int64_t best = 0;
                bool    found = false;
                for( const auto& layer : stack->layers )
                {
                    if( layer.global_copper_layer < 0 )
                        continue;
                    if( !found || ( coverlay.top ? layer.z_offset_nm > best : layer.z_offset_nm < best ) )
                    {
                        best = layer.z_offset_nm;
                        copper = static_cast<PCB_LAYER_ID>( layer.global_copper_layer );
                        found = true;
                    }
                }
            }
        }
        for( FOOTPRINT* fp : board->Footprints() )
        {
            for( PAD* pad : fp->Pads() )
            {
                if( !pad->IsOnLayer( copper ) || pad->GetAttribute() == PAD_ATTRIB::NPTH ) continue;
                SHAPE_POLY_SET shape;
                pad->TransformShapeToPolygon( shape, copper, openingMargin, ARC_HIGH_DEF, ERROR_OUTSIDE );
                SHAPE_POLY_SET hit = intersect( shape, film );
                if( positiveArea( hit ) )
                    report( DRCE_FLEX_COVERLAY_OPENING,
                            wxString::Format( _( "pad %s-%s needs a coverlay %s opening at least %s mm larger" ),
                                              fp->GetReference(), pad->GetNumber(),
                                              wxString::FromUTF8( coverlay.id ),
                                              mm( rules.coverlay_opening_margin_mm ) ),
                            anchor( hit, pad->GetPosition() ), pad, nullptr, copper );
            }
        }
    }

    // ---- Stiffeners -------------------------------------------------------------------------
    const int stiffenerClearance = pcbIUScale.mmToIU( rules.stiffener_bend_clearance_mm );
    for( const auto& stiffener : structure.stiffeners )
    {
        SHAPE_POLY_SET shape = polygon( stiffener.shape );
        for( const auto& other : structure.stiffeners )
        {
            if( &other == &stiffener )
                break;
            if( other.top != stiffener.top )
                continue;

            SHAPE_POLY_SET overlap = intersect( shape, polygon( other.shape ) );
            if( positiveArea( overlap ) )
                report( DRCE_FLEX_STIFFENER_CLEARANCE,
                        wxString::Format( _( "stiffeners %s and %s overlap on the same side" ),
                                          wxString::FromUTF8( other.id ),
                                          wxString::FromUTF8( stiffener.id ) ),
                        anchor( overlap, stiffener.shape.outline.front() ) );
        }
        SHAPE_POLY_SET excess = shape;
        excess.BooleanSubtract( regions[stiffener.region_id] );
        if( positiveArea( excess ) )
            report( DRCE_FLEX_STIFFENER_CLEARANCE,
                    wxString::Format( _( "stiffener %s extends outside its region" ),
                                      wxString::FromUTF8( stiffener.id ) ),
                    anchor( excess, stiffener.shape.outline.front() ) );
        for( const STRIP& strip : strips )
        {
            SHAPE_POLY_SET hit = intersect( shape, inflated( strip.shape, stiffenerClearance ) );
            if( positiveArea( hit ) )
                report( DRCE_FLEX_STIFFENER_CLEARANCE,
                        wxString::Format( _( "stiffener %s within %s mm of bend %s" ),
                                          wxString::FromUTF8( stiffener.id ),
                                          mm( rules.stiffener_bend_clearance_mm ),
                                          wxString::FromUTF8( strip.bend->id ) ),
                        anchor( hit, stiffener.shape.outline.front() ) );
        }
    }

    // ---- Teardrops at track junctions in flex regions ---------------------------------------
    if( rules.require_teardrops && !flexArea.IsEmpty() )
    {
        std::map<PCB_LAYER_ID, SHAPE_POLY_SET> teardrops;
        for( ZONE* zone : board->Zones() )
            if( zone->IsTeardropArea() )
                for( PCB_LAYER_ID layer : zone->GetLayerSet().Seq() )
                    teardrops[layer].BooleanAdd( *zone->Outline() );
        std::set<std::pair<BOARD_CONNECTED_ITEM*, PCB_LAYER_ID>> reported;
        auto junction = [&]( BOARD_CONNECTED_ITEM* land, PCB_TRACK* track )
        {
            const PCB_LAYER_ID layer = track->GetLayer();
            if( land->GetTeardropParams().m_Enabled || reported.contains( { land, layer } ) ) return;
            if( !flexArea.Contains( land->GetPosition() ) ) return;
            SHAPE_POLY_SET landShape;
            land->TransformShapeToPolygon( landShape, layer, track->GetWidth() / 2, ARC_HIGH_DEF, ERROR_OUTSIDE );
            if( positiveArea( intersect( landShape, teardrops[layer] ) ) ) return;
            reported.insert( { land, layer } );
            report( DRCE_FLEX_MISSING_TEARDROP,
                    wxString::Format( _( "track meets %s on flex without a teardrop" ),
                                      land->Type() == PCB_VIA_T ? _( "via" ) : _( "pad" ) ),
                    land->GetPosition(), land, track, layer );
        };
        for( PCB_TRACK* track : board->Tracks() )
        {
            if( track->Type() == PCB_VIA_T ) continue;
            for( const VECTOR2I& end : { track->GetStart(), track->GetEnd() } )
            {
                for( PCB_TRACK* other : board->Tracks() )
                    if( other->Type() == PCB_VIA_T && other->IsOnLayer( track->GetLayer() )
                        && other->HitTest( end ) && other->GetNetCode() == track->GetNetCode() )
                        junction( other, track );
                for( FOOTPRINT* fp : board->Footprints() )
                    for( PAD* pad : fp->Pads() )
                        if( pad->IsOnLayer( track->GetLayer() ) && pad->GetNetCode() == track->GetNetCode()
                            && pad->HitTest( end ) )
                            junction( pad, track );
            }
        }
    }

}

static DRC_REGISTER_TEST_PROVIDER<DRC_TEST_PROVIDER_BOARD_STRUCTURE> dummy;
