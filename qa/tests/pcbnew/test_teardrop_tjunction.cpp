/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * This program is free software: you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation, either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * Teardrops of tracks: T-junction fillets (TARGET_TJUNCTION) and track-to-track neckdowns
 * (TARGET_TRACK).  Geometry, which junctions get fillets, the keepout / other-net / board-edge
 * checks that shrink or drop them, incremental updates, settings, and DRC: valid teardrops are
 * clean, and a teardrop that does break a rule is reported.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <pcbnew_utils/board_test_utils.h>
#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <core/kicad_algo.h>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <geometry/shape_poly_set.h>
#include <geometry/shape_segment.h>
#include <netinfo.h>
#include <project/net_settings.h>
#include <netclass.h>
#include <pcb_shape.h>
#include <pcb_track.h>
#include <teardrop/teardrop.h>
#include <teardrop/teardrop_parameters.h>
#include <tool/tool_manager.h>
#include <zone.h>

#include <wx/filename.h>

#include <set>
#include <vector>


namespace
{

int mm( double aMm )
{
    return pcbIUScale.mmToIU( aMm );
}


VECTOR2I pt( double aX, double aY )
{
    return VECTOR2I( mm( aX ), mm( aY ) );
}


struct TJ_BOARD
{
    static constexpr int SIG = 1;
    static constexpr int OTHER = 2;

    TJ_BOARD( bool aTJunctions = true, bool aNeckdowns = false )
    {
        board = std::make_unique<BOARD>();
        board->Add( new NETINFO_ITEM( board.get(), wxT( "SIG" ), SIG ) );
        board->Add( new NETINFO_ITEM( board.get(), wxT( "OTHER" ), OTHER ) );

        BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();

        auto drcEngine = std::make_shared<DRC_ENGINE>( board.get(), &bds );
        drcEngine->InitEngine( wxFileName() );
        bds.m_DRCEngine = drcEngine;

        bds.m_TeardropParamsList.GetParameters( TARGET_TJUNCTION )->m_Enabled = aTJunctions;
        bds.m_TeardropParamsList.m_TargetTJunction = aTJunctions;
        bds.GetTeadropParamsList()->GetParameters( TARGET_TRACK )->m_Enabled = aNeckdowns;

        // The board: 40 x 30 mm
        PCB_SHAPE* outline = new PCB_SHAPE( board.get(), SHAPE_T::RECTANGLE );
        outline->SetLayer( Edge_Cuts );
        outline->SetStart( pt( 0, 0 ) );
        outline->SetEnd( pt( 40, 30 ) );
        outline->SetWidth( mm( 0.05 ) );
        board->Add( outline );
    }

    PCB_TRACK* track( const VECTOR2I& aStart, const VECTOR2I& aEnd, double aWidth, int aNet = SIG,
                      PCB_LAYER_ID aLayer = F_Cu )
    {
        PCB_TRACK* t = new PCB_TRACK( board.get() );
        t->SetStart( aStart );
        t->SetEnd( aEnd );
        t->SetWidth( mm( aWidth ) );
        t->SetLayer( aLayer );
        t->SetNetCode( aNet );
        board->Add( t );
        return t;
    }

    PCB_VIA* via( const VECTOR2I& aPos, int aNet = SIG )
    {
        PCB_VIA* v = new PCB_VIA( board.get() );
        v->SetPosition( aPos );
        v->SetWidth( PADSTACK::ALL_LAYERS, mm( 0.6 ) );
        v->SetDrill( mm( 0.3 ) );
        v->SetLayerPair( F_Cu, B_Cu );
        v->SetNetCode( aNet );
        board->Add( v );
        return v;
    }

    ZONE* trackKeepout( const VECTOR2I& aTopLeft, const VECTOR2I& aBottomRight )
    {
        ZONE* zone = new ZONE( board.get() );
        zone->SetIsRuleArea( true );
        zone->SetDoNotAllowTracks( true );
        zone->SetDoNotAllowVias( false );
        zone->SetDoNotAllowPads( false );
        zone->SetDoNotAllowZoneFills( false );
        zone->SetDoNotAllowFootprints( false );
        zone->SetLayerSet( LSET( { F_Cu } ) );
        zone->Outline()->NewOutline();
        zone->Outline()->Append( aTopLeft );
        zone->Outline()->Append( VECTOR2I( aBottomRight.x, aTopLeft.y ) );
        zone->Outline()->Append( aBottomRight );
        zone->Outline()->Append( VECTOR2I( aTopLeft.x, aBottomRight.y ) );
        board->Add( zone );
        return zone;
    }

    /// A full rebuild, as Edit Teardrops with no filters does.
    void update()
    {
        board->BuildConnectivity();

        TOOL_MANAGER toolMgr;
        toolMgr.SetEnvironment( board.get(), nullptr, nullptr, nullptr, nullptr );

        KI_TEST::DUMMY_TOOL* dummyTool = new KI_TEST::DUMMY_TOOL();
        toolMgr.RegisterTool( dummyTool );

        BOARD_COMMIT     commit( dummyTool );
        TEARDROP_MANAGER teardropMgr( board.get(), &toolMgr );

        teardropMgr.UpdateTeardrops( commit, nullptr, nullptr, true );
        commit.Push( wxT( "Teardrops" ), SKIP_UNDO | SKIP_SET_DIRTY | SKIP_TEARDROPS );
        board->BuildConnectivity();
    }

    /// An incremental update after aTracks changed, as an interactive edit does.
    /// Like BOARD_COMMIT, stale teardrops go while connectivity still holds the pre-edit copper.
    void updateAfterEdit( std::set<PCB_TRACK*> aTracks )
    {
        TOOL_MANAGER toolMgr;
        toolMgr.SetEnvironment( board.get(), nullptr, nullptr, nullptr, nullptr );

        KI_TEST::DUMMY_TOOL* dummyTool = new KI_TEST::DUMMY_TOOL();
        toolMgr.RegisterTool( dummyTool );

        BOARD_COMMIT              commit( dummyTool );
        TEARDROP_MANAGER          teardropMgr( board.get(), &toolMgr );
        std::vector<BOARD_ITEM*>  padsAndVias;
        std::vector<BOARD_ITEM*>  dirtyCopper( aTracks.begin(), aTracks.end() );

        teardropMgr.RemoveTeardrops( commit, &padsAndVias, &aTracks, &dirtyCopper );
        commit.Push( wxT( "Remove" ), SKIP_UNDO | SKIP_SET_DIRTY | SKIP_TEARDROPS );
        board->BuildConnectivity();

        BOARD_COMMIT commit2( dummyTool );
        teardropMgr.UpdateTeardrops( commit2, &padsAndVias, &aTracks, false );
        commit2.Push( wxT( "Teardrops" ), SKIP_UNDO | SKIP_SET_DIRTY | SKIP_TEARDROPS );
        board->BuildConnectivity();
    }

    std::vector<ZONE*> teardrops() const
    {
        std::vector<ZONE*> out;

        for( ZONE* zone : board->Zones() )
        {
            if( zone->IsTeardropArea() && zone->IsOnCopperLayer() )
                out.push_back( zone );
        }

        return out;
    }

    /// Run DRC; the errors that name a teardrop.
    std::vector<DRC_ITEM> teardropViolations( const std::set<int>& aCodes = {} )
    {
        BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();
        std::vector<DRC_ITEM>  found;
        std::set<KIID>         teardropIds;

        for( ZONE* zone : board->Zones() )
        {
            if( zone->IsTeardropArea() )
                teardropIds.insert( zone->m_Uuid );
        }

        for( int code : { DRCE_UNCONNECTED_ITEMS, DRCE_INVALID_OUTLINE, DRCE_COPPER_SLIVER,
                          DRCE_LIB_FOOTPRINT_ISSUES, DRCE_LIB_FOOTPRINT_MISMATCH,
                          DRCE_DANGLING_TRACK, DRCE_DANGLING_VIA } )
        {
            bds.m_DRCSeverities[code] = SEVERITY::RPT_SEVERITY_IGNORE;
        }

        board->BuildConnectivity();
        bds.m_DRCEngine->InitEngine( wxFileName() );
        bds.m_DRCEngine->SetViolationHandler(
                [&]( const std::shared_ptr<DRC_ITEM>& aItem, const VECTOR2I&, int,
                     const std::function<void( PCB_MARKER* )>& )
                {
                    if( bds.GetSeverity( aItem->GetErrorCode() ) != SEVERITY::RPT_SEVERITY_ERROR )
                        return;

                    if( !aCodes.empty() && !aCodes.count( aItem->GetErrorCode() ) )
                        return;

                    if( teardropIds.count( aItem->GetMainItemID() )
                            || teardropIds.count( aItem->GetAuxItemID() ) )
                    {
                        found.push_back( *aItem );
                    }
                } );

        bds.m_DRCEngine->RunTests( EDA_UNITS::MM, true, false );
        return found;
    }

    std::unique_ptr<BOARD> board;
};


SHAPE_POLY_SET outlineOf( const ZONE* aZone )
{
    SHAPE_POLY_SET poly = *aZone->Outline();
    poly.Simplify();
    return poly;
}


bool overlaps( const SHAPE_POLY_SET& a, const SHAPE_POLY_SET& b )
{
    SHAPE_POLY_SET both = a;
    both.BooleanIntersection( b );
    return both.OutlineCount() > 0 && both.Area() > 0.0;
}


SHAPE_POLY_SET rect( const VECTOR2I& aTopLeft, const VECTOR2I& aBottomRight )
{
    SHAPE_POLY_SET poly;
    poly.NewOutline();
    poly.Append( aTopLeft );
    poly.Append( VECTOR2I( aBottomRight.x, aTopLeft.y ) );
    poly.Append( aBottomRight );
    poly.Append( VECTOR2I( aTopLeft.x, aBottomRight.y ) );
    return poly;
}


// The classic T: a 0.5 mm crossing track along y = 15, a 0.25 mm stem up from x = 20
TEARDROP_MANAGER::TJUNCTION_CORNER rightCorner()
{
    TEARDROP_MANAGER::TJUNCTION_CORNER corner;
    corner.junction = pt( 20, 15 );
    corner.stemDir = VECTOR2D( 0, -1 );
    corner.crossDir = VECTOR2D( 1, 0 );
    corner.stemHalfWidth = mm( 0.125 );
    corner.crossHalfWidth = mm( 0.25 );
    corner.stemReach = mm( 10 );
    corner.crossReach = mm( 15 );
    return corner;
}

} // namespace


BOOST_AUTO_TEST_SUITE( TeardropTJunction )


BOOST_AUTO_TEST_CASE( FilletGeometry )
{
    TEARDROP_PARAMETERS prms = TEARDROP_PARAMETERS_LIST::DefaultTJunctionParameters();
    std::vector<VECTOR2I> points;

    BOOST_REQUIRE( TEARDROP_MANAGER::ComputeTJunctionFillet( prms, rightCorner(), 1.0, mm( 0.005 ),
                                                             points ) );

    SHAPE_POLY_SET fillet;
    fillet.NewOutline();

    for( const VECTOR2I& p : points )
        fillet.Append( p );

    fillet.Simplify();
    BOOST_REQUIRE_EQUAL( fillet.OutlineCount(), 1 );

    // 100% L: up to one crossing width (0.5 mm) above the crossing track edge (y = 14.75);
    // 300% W: 1.5 mm wide in all, so the right fillet ends 0.75 mm right of the stem centre.
    BOX2I box = fillet.BBox();
    BOOST_CHECK_LE( std::abs( box.GetTop() - mm( 14.25 ) ), mm( 0.002 ) );
    BOOST_CHECK_LE( std::abs( box.GetRight() - mm( 20.75 ) ), mm( 0.002 ) );

    // It covers the inside corner, just off both edges, and joins the copper of both tracks
    BOOST_CHECK( fillet.Contains( pt( 20.125 + 0.02, 14.75 - 0.02 ) ) );
    BOOST_CHECK( fillet.Contains( pt( 20.05, 14.9 ) ) );

    // Curved: concave, so the point of the chamfer's line midway is outside the fillet
    BOOST_CHECK( !fillet.Contains( pt( 20.125 + 0.62 * 0.5, 14.75 - 0.5 * 0.5 + 0.01 ) ) );

    // It never reaches over the stem to the other side
    BOOST_CHECK_GE( box.GetLeft(), mm( 20 ) - 1 );

    // Smaller at a smaller scale
    std::vector<VECTOR2I> half;
    BOOST_REQUIRE( TEARDROP_MANAGER::ComputeTJunctionFillet( prms, rightCorner(), 0.5, mm( 0.005 ),
                                                             half ) );
    SHAPE_POLY_SET halfPoly;
    halfPoly.NewOutline();

    for( const VECTOR2I& p : half )
        halfPoly.Append( p );

    BOOST_CHECK_LT( halfPoly.Area(), fillet.Area() );

    // A stem nearly in line with the crossing track is a bend, not a T
    TEARDROP_MANAGER::TJUNCTION_CORNER shallow = rightCorner();
    shallow.stemDir = VECTOR2D( 1, -0.2 );
    BOOST_CHECK( !TEARDROP_MANAGER::ComputeTJunctionFillet( prms, shallow, 1.0, mm( 0.005 ), points ) );

    // Not past the end of a short crossing track
    TEARDROP_MANAGER::TJUNCTION_CORNER shortCross = rightCorner();
    shortCross.crossReach = mm( 0.5 );
    BOOST_REQUIRE( TEARDROP_MANAGER::ComputeTJunctionFillet( prms, shortCross, 1.0, mm( 0.005 ), points ) );

    for( const VECTOR2I& p : points )
        BOOST_CHECK_LE( p.x, mm( 20.5 ) );
}


BOOST_AUTO_TEST_CASE( StraightEdgesMakeAChamfer )
{
    TEARDROP_PARAMETERS prms = TEARDROP_PARAMETERS_LIST::DefaultTJunctionParameters();
    prms.m_CurvedEdges = false;

    std::vector<VECTOR2I> points;
    BOOST_REQUIRE( TEARDROP_MANAGER::ComputeTJunctionFillet( prms, rightCorner(), 1.0, mm( 0.005 ), points ) );
    BOOST_CHECK_EQUAL( points.size(), 5u );   // centre, up the stem, two flank ends, back
}


BOOST_AUTO_TEST_CASE( TrackThroughTheJunctionGetsTwoFillets )
{
    TJ_BOARD   b;
    PCB_TRACK* cross = b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    PCB_TRACK* stem = b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );

    b.update();

    std::vector<ZONE*> fillets = b.teardrops();
    BOOST_REQUIRE_EQUAL( fillets.size(), 2u );

    SHAPE_POLY_SET left = rect( pt( 19, 14 ), pt( 20, 15 ) );
    SHAPE_POLY_SET right = rect( pt( 20, 14 ), pt( 21, 15 ) );
    int            onLeft = 0, onRight = 0;

    for( ZONE* zone : fillets )
    {
        BOOST_CHECK( zone->GetTeardropAreaType() == TEARDROP_TYPE::TD_TRACKEND );
        BOOST_CHECK_EQUAL( zone->GetNetCode(), TJ_BOARD::SIG );
        BOOST_CHECK_EQUAL( zone->GetFirstLayer(), F_Cu );

        SHAPE_POLY_SET poly = outlineOf( zone );
        onLeft += poly.Contains( pt( 19.85, 14.73 ) );
        onRight += poly.Contains( pt( 20.15, 14.73 ) );

        // Connected to both tracks, so connectivity ties it to them (and staleness follows)
        auto connected = b.board->GetConnectivity()->GetConnectedTracks( zone );
        BOOST_CHECK( alg::contains( connected, cross ) );
        BOOST_CHECK( alg::contains( connected, stem ) );
    }

    BOOST_CHECK_EQUAL( onLeft, 1 );
    BOOST_CHECK_EQUAL( onRight, 1 );

    // The two are mirror images
    BOOST_CHECK_CLOSE( fillets[0]->Outline()->Area(), fillets[1]->Outline()->Area(), 1.0 );

    // Rebuilding gives the same UUIDs (they derive from the tracks), so nothing churns
    std::set<KIID> before;

    for( ZONE* zone : fillets )
        before.insert( zone->m_Uuid );

    b.update();
    std::set<KIID> after;

    for( ZONE* zone : b.teardrops() )
        after.insert( zone->m_Uuid );

    BOOST_CHECK( before == after );
}


BOOST_AUTO_TEST_CASE( CrossingTrackSplitAtTheJunction )
{
    TJ_BOARD b;
    b.track( pt( 5, 15 ), pt( 20, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );

    b.update();
    BOOST_CHECK_EQUAL( b.teardrops().size(), 2u );
}


BOOST_AUTO_TEST_CASE( FourWayCrossingGetsFourFillets )
{
    TJ_BOARD b;
    b.track( pt( 5, 15 ), pt( 20, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
    b.track( pt( 20, 15 ), pt( 20, 25 ), 0.25 );

    b.update();
    BOOST_CHECK_EQUAL( b.teardrops().size(), 4u );
}


BOOST_AUTO_TEST_CASE( NoFilletWhereThereIsNoT )
{
    {
        // A bend
        TJ_BOARD b;
        b.track( pt( 5, 15 ), pt( 20, 15 ), 0.5 );
        b.track( pt( 20, 15 ), pt( 20, 5 ), 0.5 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
    {
        // A Y: no two arms in line
        TJ_BOARD b;
        b.track( pt( 20, 15 ), pt( 10, 10 ), 0.5 );
        b.track( pt( 20, 15 ), pt( 30, 10 ), 0.5 );
        b.track( pt( 20, 15 ), pt( 20, 25 ), 0.25 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
    {
        // A stem ending on the end of the crossing track is a corner
        TJ_BOARD b;
        b.track( pt( 5, 15 ), pt( 20, 15 ), 0.5 );
        b.track( pt( 20.1, 15 ), pt( 20.1, 5 ), 0.25 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
    {
        // A junction on a via belongs to the via's teardrops
        TJ_BOARD b;
        b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
        b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
        b.via( pt( 20, 15 ) );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
    {
        // A stem wider than the limit (default 100% of the crossing width)
        TJ_BOARD b;
        b.track( pt( 5, 15 ), pt( 35, 15 ), 0.25 );
        b.track( pt( 20, 15 ), pt( 20, 5 ), 0.5 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
    {
        // T-junction teardrops off
        TJ_BOARD b( false );
        b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
        b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 0u );
    }
}


BOOST_AUTO_TEST_CASE( KeepoutDropsTheFilletInIt )
{
    TJ_BOARD b;
    b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );

    // Bars tracks over the whole left corner, from the stem edge out
    ZONE* keepout = b.trackKeepout( pt( 18, 13 ), pt( 19.87, 14.74 ) );

    b.update();

    std::vector<ZONE*> fillets = b.teardrops();
    BOOST_REQUIRE_EQUAL( fillets.size(), 1u );

    SHAPE_POLY_SET poly = outlineOf( fillets[0] );
    BOOST_CHECK( poly.Contains( pt( 20.15, 14.73 ) ) );    // the right one
    BOOST_CHECK( !overlaps( poly, *keepout->Outline() ) );

    BOOST_CHECK( b.teardropViolations().empty() );
}


BOOST_AUTO_TEST_CASE( KeepoutShrinksTheFilletNearIt )
{
    TJ_BOARD b;
    b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
    b.update();

    double fullArea = 0;

    for( ZONE* zone : b.teardrops() )
        fullArea = std::max( fullArea, zone->Outline()->Area() );

    // A keepout over the outer part of the right fillet only
    TJ_BOARD b2;
    b2.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    b2.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
    ZONE* keepout = b2.trackKeepout( pt( 20.5, 13 ), pt( 22, 14.74 ) );
    b2.update();

    std::vector<ZONE*> fillets = b2.teardrops();
    BOOST_REQUIRE_EQUAL( fillets.size(), 2u );

    for( ZONE* zone : fillets )
    {
        SHAPE_POLY_SET poly = outlineOf( zone );
        BOOST_CHECK( !overlaps( poly, *keepout->Outline() ) );

        if( poly.Contains( pt( 20.15, 14.73 ) ) )
            BOOST_CHECK_LT( zone->Outline()->Area(), fullArea * 0.99 );
    }

    BOOST_CHECK( b2.teardropViolations().empty() );
}


BOOST_AUTO_TEST_CASE( OtherNetCopperShrinksOrDropsTheFillet )
{
    TJ_BOARD   b;
    b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );

    // Another net's track passing close above the right corner
    PCB_TRACK* other = b.track( pt( 20.6, 14.1 ), pt( 30, 14.1 ), 0.2, TJ_BOARD::OTHER );

    b.update();

    int clearance = b.board->GetDesignSettings().m_NetSettings->GetDefaultNetclass()->GetClearance();
    std::shared_ptr<SHAPE> otherShape = other->GetEffectiveShape( F_Cu );

    for( ZONE* zone : b.teardrops() )
    {
        int actual = 0;
        SHAPE_POLY_SET poly = outlineOf( zone );

        BOOST_CHECK( !poly.Collide( otherShape.get(),
                                    clearance - b.board->GetDesignSettings().GetDRCEpsilon() - 1,
                                    &actual ) );
    }

    BOOST_CHECK( b.teardropViolations().empty() );
}


BOOST_AUTO_TEST_CASE( BoardEdgeClearanceShrinksOrDropsTheFillet )
{
    TJ_BOARD b;

    // A T right by the top edge: the stem runs up to y = 0.9 mm, the fillets would reach the
    // edge clearance
    b.track( pt( 5, 1.6 ), pt( 35, 1.6 ), 0.5 );
    b.track( pt( 20, 1.6 ), pt( 23, 1.6 - 0.9 ), 0.25 );   // a slanted stem toward the edge
    b.track( pt( 10, 1.6 ), pt( 10, 10 ), 0.25 );            // and one going away from it

    b.update();

    int edgeClearance = b.board->GetDesignSettings().m_CopperEdgeClearance;
    SHAPE_POLY_SET board = rect( pt( 0, 0 ), pt( 40, 30 ) );
    SHAPE_POLY_SET inner = board;
    inner.Deflate( edgeClearance - b.board->GetDesignSettings().GetDRCEpsilon(),
                   CORNER_STRATEGY::CHAMFER_ALL_CORNERS, mm( 0.001 ) );

    BOOST_CHECK( !b.teardrops().empty() );

    for( ZONE* zone : b.teardrops() )
    {
        SHAPE_POLY_SET outside = outlineOf( zone );
        outside.BooleanSubtract( inner );
        BOOST_CHECK( outside.OutlineCount() == 0 || outside.Area() <= 0.0 );
    }

    BOOST_CHECK( b.teardropViolations().empty() );
}


BOOST_AUTO_TEST_CASE( NeckdownRespectsKeepouts )
{
    {
        TJ_BOARD b( false, true );
        b.track( pt( 5, 15 ), pt( 20, 15 ), 1.0 );
        b.track( pt( 20, 15 ), pt( 35, 15 ), 0.25 );
        b.update();
        BOOST_CHECK_EQUAL( b.teardrops().size(), 1u );
        BOOST_CHECK( b.teardropViolations().empty() );
    }
    {
        // The neckdown's flare would reach into the keepout above the narrow track
        TJ_BOARD b( false, true );
        b.track( pt( 5, 15 ), pt( 20, 15 ), 1.0 );
        b.track( pt( 20, 15 ), pt( 35, 15 ), 0.25 );
        ZONE* keepout = b.trackKeepout( pt( 20.05, 13 ), pt( 24, 14.86 ) );
        b.update();

        for( ZONE* zone : b.teardrops() )
            BOOST_CHECK( !overlaps( outlineOf( zone ), *keepout->Outline() ) );

        BOOST_CHECK( b.teardropViolations().empty() );
    }
}


BOOST_AUTO_TEST_CASE( IncrementalUpdatesNeverDuplicate )
{
    TJ_BOARD   b;
    PCB_TRACK* cross = b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    PCB_TRACK* stem = b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
    PCB_TRACK* elsewhere = b.track( pt( 5, 25 ), pt( 35, 25 ), 0.25 );

    b.update();
    BOOST_REQUIRE_EQUAL( b.teardrops().size(), 2u );

    // An edit elsewhere leaves them be
    b.updateAfterEdit( { elsewhere } );
    BOOST_CHECK_EQUAL( b.teardrops().size(), 2u );

    // The stem moves: rebuilt where it now meets the crossing track
    stem->SetStart( pt( 25, 15 ) );
    stem->SetEnd( pt( 25, 5 ) );
    b.updateAfterEdit( { stem } );

    std::vector<ZONE*> fillets = b.teardrops();
    BOOST_REQUIRE_EQUAL( fillets.size(), 2u );

    for( ZONE* zone : fillets )
        BOOST_CHECK_GT( zone->Outline()->BBox().GetCenter().x, mm( 23 ) );

    // The crossing track changes width: rebuilt too
    cross->SetWidth( mm( 0.6 ) );
    b.updateAfterEdit( { cross } );
    BOOST_CHECK_EQUAL( b.teardrops().size(), 2u );
}


BOOST_AUTO_TEST_CASE( ValidTeardropsAreDrcClean )
{
    TJ_BOARD b( true, true );
    b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
    b.track( pt( 20, 15 ), pt( 20, 5 ), 0.25 );
    b.track( pt( 12, 15 ), pt( 12, 25 ), 0.25 );
    b.track( pt( 5, 8 ), pt( 12, 8 ), 1.0 );       // a neckdown
    b.track( pt( 12, 8 ), pt( 16, 8 ), 0.25 );
    b.track( pt( 20.8, 13.6 ), pt( 30, 13.6 ), 0.2, TJ_BOARD::OTHER );   // a neighbour

    b.update();
    BOOST_CHECK_GE( b.teardrops().size(), 5u );

    std::vector<DRC_ITEM> violations = b.teardropViolations();

    for( const DRC_ITEM& item : violations )
        BOOST_TEST_MESSAGE( item.GetErrorMessage( false ) );

    BOOST_CHECK( violations.empty() );
}


// DRC takes a teardrop for a track: one that does break a rule is reported
BOOST_AUTO_TEST_CASE( DrcReportsTeardropsThatBreakRules )
{
    auto addTeardrop =
            [&]( TJ_BOARD& aBoard, const SHAPE_POLY_SET& aShape ) -> ZONE*
            {
                ZONE* zone = new ZONE( aBoard.board.get() );
                zone->SetTeardropAreaType( TEARDROP_TYPE::TD_TRACKEND );
                zone->SetLayer( F_Cu );
                zone->SetNetCode( TJ_BOARD::SIG );
                zone->SetLocalClearance( 0 );
                zone->SetMinThickness( mm( 0.0254 ) );
                *zone->Outline() = aShape;
                zone->SetFilledPolysList( F_Cu, aShape );
                zone->SetIsFilled( true );
                aBoard.board->Add( zone );
                return zone;
            };

    {
        TJ_BOARD b( false );
        b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
        b.trackKeepout( pt( 21, 13 ), pt( 23, 14.5 ) );
        addTeardrop( b, rect( pt( 20, 14 ), pt( 22, 15 ) ) );

        BOOST_CHECK( !b.teardropViolations( { DRCE_ALLOWED_ITEMS } ).empty() );
    }
    {
        TJ_BOARD b( false );
        b.track( pt( 5, 1 ), pt( 35, 1 ), 0.5 );
        addTeardrop( b, rect( pt( 20, 0.1 ), pt( 22, 1 ) ) );

        BOOST_CHECK( !b.teardropViolations( { DRCE_EDGE_CLEARANCE } ).empty() );
    }
    {
        TJ_BOARD b( false );
        b.track( pt( 5, 15 ), pt( 35, 15 ), 0.5 );
        b.track( pt( 20, 14.2 ), pt( 30, 14.2 ), 0.2, TJ_BOARD::OTHER );
        addTeardrop( b, rect( pt( 20, 14.3 ), pt( 22, 15 ) ) );

        BOOST_CHECK( !b.teardropViolations( { DRCE_CLEARANCE, DRCE_SHORTING_ITEMS } ).empty() );
    }
    {
        // Past the board outline altogether, not just near it
        TJ_BOARD b( false );
        b.track( pt( 5, 1 ), pt( 35, 1 ), 0.5 );
        addTeardrop( b, rect( pt( 20, -2 ), pt( 22, 1 ) ) );

        BOOST_CHECK( !b.teardropViolations( { DRCE_EDGE_CLEARANCE,
                                              DRCE_COPPER_OUTSIDE_BOARD } ).empty() );
    }
}


BOOST_AUTO_TEST_CASE( SettingsRoundTrip )
{
    BOOST_CHECK_EQUAL( GetTeardropTargetCanonicalName( TARGET_TJUNCTION ), "td_t_junction" );
    BOOST_CHECK_EQUAL( GetTeardropTargetTypeFromCanonicalName( "td_t_junction" ), TARGET_TJUNCTION );

    TEARDROP_PARAMETERS_LIST list;
    BOOST_CHECK_EQUAL( list.GetParametersCount(), (size_t) TARGET_COUNT );
    BOOST_CHECK( !list.m_TargetTJunction );
    BOOST_CHECK( !list.GetParameters( TARGET_TJUNCTION )->m_Enabled );
    BOOST_CHECK_EQUAL( list.GetParameters( TARGET_TJUNCTION )->m_BestLengthRatio, 1.0 );
    BOOST_CHECK_EQUAL( list.GetParameters( TARGET_TJUNCTION )->m_BestWidthRatio, 3.0 );

    // Saved with the project and read back
    BOARD                  source;
    BOARD_DESIGN_SETTINGS& bds = source.GetDesignSettings();
    TEARDROP_PARAMETERS*   prms = bds.m_TeardropParamsList.GetParameters( TARGET_TJUNCTION );

    bds.m_TeardropParamsList.m_TargetTJunction = true;
    prms->m_Enabled = true;
    prms->m_BestLengthRatio = 1.5;
    prms->m_BestWidthRatio = 4.0;
    prms->m_TdMaxLen = mm( 1.25 );
    prms->m_CurvedEdges = false;

    bds.Store();

    // Reset, then read back what was stored
    bds.m_TeardropParamsList = TEARDROP_PARAMETERS_LIST();
    bds.Load();

    BOARD_DESIGN_SETTINGS& loaded = bds;

    TEARDROP_PARAMETERS* back = loaded.m_TeardropParamsList.GetParameters( TARGET_TJUNCTION );
    BOOST_CHECK( loaded.m_TeardropParamsList.m_TargetTJunction );
    BOOST_CHECK( back->m_Enabled );
    BOOST_CHECK_EQUAL( back->m_BestLengthRatio, 1.5 );
    BOOST_CHECK_EQUAL( back->m_BestWidthRatio, 4.0 );
    BOOST_CHECK_EQUAL( back->m_TdMaxLen, mm( 1.25 ) );
    BOOST_CHECK( !back->m_CurvedEdges );

    // The neckdown parameters are their own
    BOOST_CHECK( !( *back == *loaded.m_TeardropParamsList.GetParameters( TARGET_TRACK ) ) );
}


// The T-junction ratios run past 1 (a 300% span); validation must not refuse the defaults, or every
// SetBoardDesignRules over the API fails.
BOOST_AUTO_TEST_CASE( DefaultSettingsValidate )
{
    BOARD_DESIGN_SETTINGS bds( nullptr, "" );

    auto teardropErrors =
            [&]()
            {
                int count = 0;

                for( const BOARD_DESIGN_SETTINGS::VALIDATION_ERROR& error : bds.ValidateDesignRules() )
                {
                    if( error.setting_name.Contains( wxS( "teardrop" ) ) )
                        count++;
                }

                return count;
            };

    BOOST_CHECK_EQUAL( teardropErrors(), 0 );

    TEARDROP_PARAMETERS* tj = bds.m_TeardropParamsList.GetParameters( TARGET_TJUNCTION );
    BOOST_CHECK_CLOSE( tj->m_BestWidthRatio, 3.0, 1e-9 );

    tj->m_BestWidthRatio = 10.5;
    BOOST_CHECK_EQUAL( teardropErrors(), 1 );

    tj->m_BestWidthRatio = 3.0;
    bds.m_TeardropParamsList.GetParameters( TARGET_TRACK )->m_BestWidthRatio = 3.0;
    BOOST_CHECK_EQUAL( teardropErrors(), 1 );   // still a fraction for neckdowns
}


BOOST_AUTO_TEST_SUITE_END()
