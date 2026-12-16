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
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <memory>
#include <set>
#include <string>
#include <vector>

#include <boost/test/unit_test.hpp>
#include <wx/filename.h>

#include <qa_utils/wx_utils/unit_test_utils.h>
#include <pcbnew_utils/board_test_utils.h>

#include <api/api_handler_pcb.h>
#include <api/backplane/replicate_layout.pb.h>
#include <api/common/commands/editor_commands.pb.h>
#include <api/common/envelope.pb.h>
#include <api/common/types/base_types.pb.h>
#include <api/headless_pcb_context.h>
#include <board.h>
#include <footprint.h>
#include <geometry/shape_line_chain.h>
#include <lib_id.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_group.h>
#include <pcb_shape.h>
#include <pcb_track.h>
#include <settings/settings_manager.h>
#include <tools/multichannel_tool.h>
#include <zone.h>


namespace
{

int mm( double aMm )
{
    return pcbIUScale.mmToIU( aMm );
}


kiapi::common::types::DocumentSpecifier makeBoardDocument( const BOARD& aBoard )
{
    kiapi::common::types::DocumentSpecifier doc;
    doc.set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    doc.set_board_filename( wxFileName( aBoard.GetFileName() ).GetFullName().ToStdString() );
    return doc;
}


struct REPLICATE_FIXTURE
{
    SETTINGS_MANAGER                      m_settingsManager;
    std::shared_ptr<HEADLESS_PCB_CONTEXT> m_context;

    REPLICATE_FIXTURE() { m_settingsManager.LoadProject( wxEmptyString ); }

    BOARD* makeSyntheticBoard()
    {
        auto board = std::make_unique<BOARD>();
        board->SetFileName( wxS( "replicate_test.kicad_pcb" ) );
        BOARD* raw = board.get();
        m_context = std::make_shared<HEADLESS_PCB_CONTEXT>( std::move( board ),
                                                            &m_settingsManager.Prj(), nullptr );
        return raw;
    }

    BOARD* loadRealBoard( const wxString& aRelPath )
    {
        std::unique_ptr<BOARD> board;
        KI_TEST::LoadBoard( m_settingsManager, aRelPath, board );
        BOARD* raw = board.get();
        m_context = std::make_shared<HEADLESS_PCB_CONTEXT>( std::move( board ),
                                                            &m_settingsManager.Prj(), nullptr );
        return raw;
    }

    NETINFO_ITEM* addNet( BOARD* aBoard, const wxString& aName )
    {
        if( NETINFO_ITEM* existing = aBoard->FindNet( aName ) )
            return existing;

        NETINFO_ITEM* net = new NETINFO_ITEM( aBoard, aName );
        aBoard->Add( net );
        return net;
    }

    FOOTPRINT* addTwoPadFootprint( BOARD* aBoard, const wxString& aRef, const LIB_ID& aFpid,
                                   const wxString& aSheetPath, VECTOR2I aPos, double aAngleDeg,
                                   NETINFO_ITEM* aNet1, NETINFO_ITEM* aNet2 )
    {
        FOOTPRINT* fp = new FOOTPRINT( aBoard );
        fp->SetFPID( aFpid );
        fp->SetReference( aRef );
        fp->SetValue( aFpid.GetLibItemName() );
        fp->SetSheetname( aSheetPath );
        fp->SetSheetfile( wxS( "phase.kicad_sch" ) );
        fp->SetPosition( aPos );

        auto addPad = [&]( const wxString& aNum, VECTOR2I aLocalPos, NETINFO_ITEM* aNet )
        {
            PAD* pad = new PAD( fp );
            pad->SetNumber( aNum );
            pad->SetAttribute( PAD_ATTRIB::SMD );
            pad->SetShape( F_Cu, PAD_SHAPE::RECTANGLE );
            pad->SetSize( F_Cu, VECTOR2I( mm( 1.0 ), mm( 1.0 ) ) );
            pad->SetLayerSet( PAD::SMDMask() );
            pad->SetPosition( aPos + aLocalPos );

            if( aNet )
                pad->SetNet( aNet );

            fp->Add( pad );
        };

        addPad( wxS( "1" ), VECTOR2I( mm( -1.0 ), 0 ), aNet1 );
        addPad( wxS( "2" ), VECTOR2I( mm( 1.0 ), 0 ), aNet2 );

        if( aAngleDeg != 0.0 )
            fp->SetOrientationDegrees( aAngleDeg );

        aBoard->Add( fp );
        return fp;
    }

    struct PHASE_CHANNEL
    {
        FOOTPRINT*    q = nullptr;
        FOOTPRINT*    r = nullptr;
        NETINFO_ITEM* sw = nullptr;
        NETINFO_ITEM* gate = nullptr;
    };

    PHASE_CHANNEL addPhase( BOARD* aBoard, int aIndex, NETINFO_ITEM* aGnd,
                            VECTOR2I aQPos, double aQRot, VECTOR2I aRPos, double aRRot )
    {
        wxString sheet = wxString::Format( wxS( "/Phase%d/" ), aIndex );
        PHASE_CHANNEL ch;
        ch.sw = addNet( aBoard, wxString::Format( wxS( "/Phase%d/SW" ), aIndex ) );
        ch.gate = addNet( aBoard, wxString::Format( wxS( "/Phase%d/GATE" ), aIndex ) );

        LIB_ID fpidQ( wxS( "TestLib" ), wxS( "MOSFET_2P" ) );
        LIB_ID fpidR( wxS( "TestLib" ), wxS( "RES_2P" ) );

        ch.q = addTwoPadFootprint( aBoard, wxString::Format( wxS( "Q%d" ), aIndex ), fpidQ, sheet,
                                   aQPos, aQRot, aGnd, ch.sw );
        ch.r = addTwoPadFootprint( aBoard, wxString::Format( wxS( "R%d" ), aIndex ), fpidR, sheet,
                                   aRPos, aRRot, ch.sw, ch.gate );
        return ch;
    }

    PCB_TRACK* addTrack( BOARD* aBoard, VECTOR2I aStart, VECTOR2I aEnd, PCB_LAYER_ID aLayer,
                         NETINFO_ITEM* aNet )
    {
        PCB_TRACK* track = new PCB_TRACK( aBoard );
        track->SetStart( aStart );
        track->SetEnd( aEnd );
        track->SetWidth( mm( 0.5 ) );
        track->SetLayer( aLayer );
        track->SetNet( aNet );
        aBoard->Add( track );
        return track;
    }

    PCB_VIA* addVia( BOARD* aBoard, VECTOR2I aPos, NETINFO_ITEM* aNet )
    {
        PCB_VIA* via = new PCB_VIA( aBoard );
        via->SetPosition( aPos );
        via->SetWidth( F_Cu, mm( 0.8 ) );
        via->SetDrill( mm( 0.4 ) );
        via->SetLayerPair( F_Cu, B_Cu );
        via->SetNet( aNet );
        aBoard->Add( via );
        return via;
    }

    ZONE* addCopperZone( BOARD* aBoard, VECTOR2I aMin, VECTOR2I aMax, PCB_LAYER_ID aLayer,
                         NETINFO_ITEM* aNet, const wxString& aName )
    {
        ZONE* zone = new ZONE( aBoard );
        zone->SetZoneName( aName );
        zone->SetLayer( aLayer );
        zone->SetNet( aNet );
        SHAPE_LINE_CHAIN outline;
        outline.Append( aMin );
        outline.Append( VECTOR2I( aMax.x, aMin.y ) );
        outline.Append( aMax );
        outline.Append( VECTOR2I( aMin.x, aMax.y ) );
        outline.SetClosed( true );
        zone->AddPolygon( outline );
        aBoard->Add( zone );
        return zone;
    }

    ZONE* addPlacementRuleArea( BOARD* aBoard, const wxString& aName, const wxString& aSheetSource,
                                VECTOR2I aMin, VECTOR2I aMax )
    {
        ZONE* zone = new ZONE( aBoard );
        SHAPE_LINE_CHAIN outline;
        outline.Append( aMin );
        outline.Append( VECTOR2I( aMax.x, aMin.y ) );
        outline.Append( aMax );
        outline.Append( VECTOR2I( aMin.x, aMax.y ) );
        outline.SetClosed( true );
        MULTICHANNEL_TOOL::ConfigurePlacementAreaZone( zone, outline, true );
        zone->SetZoneName( aName );
        zone->SetPlacementAreaSourceType( PLACEMENT_SOURCE_T::SHEETNAME );
        zone->SetPlacementAreaSource( aSheetSource );
        aBoard->Add( zone );
        return zone;
    }

    PCB_SHAPE* addSilkLine( BOARD* aBoard, VECTOR2I aStart, VECTOR2I aEnd )
    {
        PCB_SHAPE* shape = new PCB_SHAPE( aBoard );
        shape->SetShape( SHAPE_T::SEGMENT );
        shape->SetLayer( F_SilkS );
        shape->SetStart( aStart );
        shape->SetEnd( aEnd );
        shape->SetWidth( mm( 0.15 ) );
        aBoard->Add( shape );
        return shape;
    }

    API_RESULT callReplicate( API_HANDLER_PCB& aHandler, const kiapi::backplane::ReplicateLayout& aCmd,
                              kiapi::backplane::ReplicateLayoutResponse* aOut,
                              const std::string& aClient = "kicad.qa" )
    {
        kiapi::common::ApiRequest request;
        request.mutable_header()->set_client_name( aClient );
        BOOST_REQUIRE( request.mutable_message()->PackFrom( aCmd ) );

        API_RESULT res = aHandler.Handle( request );

        if( res.has_value() && aOut )
            BOOST_REQUIRE( res->message().UnpackTo( aOut ) );

        return res;
    }
};

} // namespace


BOOST_FIXTURE_TEST_SUITE( ApiReplicateLayout, REPLICATE_FIXTURE )


BOOST_AUTO_TEST_CASE( ReplicateHierarchicalSheetsWithExplicitOffsetsAndSelectiveCopy )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );

    PHASE_CHANNEL ph1 = addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0,
                                  VECTOR2I( mm( 26 ), mm( 30 ) ), 90.0 );
    PHASE_CHANNEL ph2 = addPhase( board, 2, gnd, VECTOR2I( mm( 100 ), mm( 100 ) ), 0.0,
                                  VECTOR2I( mm( 105 ), mm( 100 ) ), 0.0 );
    PHASE_CHANNEL ph3 = addPhase( board, 3, gnd, VECTOR2I( mm( 120 ), mm( 100 ) ), 0.0,
                                  VECTOR2I( mm( 125 ), mm( 100 ) ), 0.0 );

    // Route Phase1: track + via + copper pour on /Phase1/SW, plus a silkscreen line inside Phase1.
    addTrack( board, VECTOR2I( mm( 21 ), mm( 30 ) ), VECTOR2I( mm( 26 ), mm( 30 ) ), F_Cu, ph1.sw );
    addVia( board, VECTOR2I( mm( 23 ), mm( 30 ) ), ph1.sw );
    addCopperZone( board, VECTOR2I( mm( 21 ), mm( 29 ) ), VECTOR2I( mm( 25 ), mm( 31 ) ), F_Cu,
                   ph1.sw, wxS( "SW_Pour_1" ) );
    addSilkLine( board, VECTOR2I( mm( 21 ), mm( 29.5 ) ), VECTOR2I( mm( 25 ), mm( 29.5 ) ) );

    board->BuildConnectivity();

    API_HANDLER_PCB                   handler( m_context );
    kiapi::backplane::ReplicateLayout cmd;
    *cmd.mutable_board() = makeBoardDocument( *board );
    cmd.set_source( "Phase1" );

    auto* t2 = cmd.add_targets();
    t2->set_name( "Phase2" );
    t2->mutable_offset()->set_x_nm( mm( 20 ) );
    t2->mutable_offset()->set_y_nm( 0 );

    auto* t3 = cmd.add_targets();
    t3->set_name( "Phase3" );
    t3->mutable_offset()->set_x_nm( mm( 40 ) );
    t3->mutable_offset()->set_y_nm( 0 );
    t3->mutable_rotation()->set_value_degrees( 90.0 );

    cmd.set_copy_placement( true );
    cmd.set_copy_tracks( true );
    cmd.set_copy_zones( true );
    cmd.set_copy_drawings( false );

    kiapi::backplane::ReplicateLayoutResponse resp;
    API_RESULT res = callReplicate( handler, cmd, &resp );
    BOOST_REQUIRE_MESSAGE( res.has_value(),
                           ( res.has_value() ? std::string() : res.error().error_message() ) );

    BOOST_CHECK( resp.all_succeeded() );
    BOOST_CHECK_EQUAL( resp.succeeded_count(), 2 );
    BOOST_CHECK_EQUAL( resp.failed_count(), 0 );
    BOOST_CHECK_EQUAL( resp.resolved_source_kind(), kiapi::backplane::RCK_SHEET );
    BOOST_REQUIRE_EQUAL( resp.results_size(), 2 );

    // Phase2: pure +20mm X translation
    BOOST_CHECK( resp.results( 0 ).ok() );
    BOOST_CHECK_EQUAL( resp.results( 0 ).footprints_moved(), 2 );
    BOOST_CHECK_GE( resp.results( 0 ).tracks_created(), 2 ); // track + via
    BOOST_CHECK_EQUAL( resp.results( 0 ).zones_created(), 1 );
    BOOST_CHECK_EQUAL( resp.results( 0 ).drawings_created(), 0 );

    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), VECTOR2I( mm( 40 ), mm( 30 ) ) );
    BOOST_CHECK_EQUAL( ph2.r->GetPosition(), VECTOR2I( mm( 46 ), mm( 30 ) ) );
    BOOST_CHECK_CLOSE( ph2.r->GetOrientationDegrees(), 90.0, 0.01 );

    // Phase3: rotated 90 deg around Phase1 center + (+40mm, 0)
    BOOST_CHECK( resp.results( 1 ).ok() );
    BOOST_CHECK_EQUAL( resp.results( 1 ).footprints_moved(), 2 );
    BOOST_CHECK_GE( resp.results( 1 ).tracks_created(), 2 );
    BOOST_CHECK_EQUAL( resp.results( 1 ).zones_created(), 1 );
    BOOST_CHECK_EQUAL( resp.results( 1 ).drawings_created(), 0 );
    BOOST_CHECK_CLOSE( ph3.q->GetOrientationDegrees(), 90.0, 0.01 );
    BOOST_CHECK_CLOSE( ph3.r->GetOrientationDegrees(), 180.0, 0.01 );

    // Verify copied tracks and zones were remapped to /Phase2/SW and /Phase3/SW
    int ph2Tracks = 0, ph3Tracks = 0;

    for( PCB_TRACK* tr : board->Tracks() )
    {
        if( tr->GetNetCode() == ph2.sw->GetNetCode() )
            ph2Tracks++;
        else if( tr->GetNetCode() == ph3.sw->GetNetCode() )
            ph3Tracks++;
    }

    BOOST_CHECK_GE( ph2Tracks, 2 );
    BOOST_CHECK_GE( ph3Tracks, 2 );

    int ph2Zones = 0, ph3Zones = 0;

    for( ZONE* z : board->Zones() )
    {
        if( z->GetIsRuleArea() )
            continue;

        if( z->GetNetCode() == ph2.sw->GetNetCode() )
            ph2Zones++;
        else if( z->GetNetCode() == ph3.sw->GetNetCode() )
            ph3Zones++;
    }

    BOOST_CHECK_EQUAL( ph2Zones, 1 );
    BOOST_CHECK_EQUAL( ph3Zones, 1 );

    // Drawings were disabled, so only the original silkscreen line exists
    BOOST_CHECK_EQUAL( board->Drawings().size(), 1u );
}


BOOST_AUTO_TEST_CASE( ReplicateDryRunDoesNotMutateBoard )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );

    PHASE_CHANNEL ph1 = addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0,
                                  VECTOR2I( mm( 26 ), mm( 30 ) ), 0.0 );
    PHASE_CHANNEL ph2 = addPhase( board, 2, gnd, VECTOR2I( mm( 90 ), mm( 80 ) ), 0.0,
                                  VECTOR2I( mm( 96 ), mm( 80 ) ), 0.0 );

    addTrack( board, VECTOR2I( mm( 21 ), mm( 30 ) ), VECTOR2I( mm( 25 ), mm( 30 ) ), F_Cu, ph1.sw );
    board->BuildConnectivity();

    const VECTOR2I q2Before = ph2.q->GetPosition();
    const size_t   tracksBefore = board->Tracks().size();

    API_HANDLER_PCB                   handler( m_context );
    kiapi::backplane::ReplicateLayout cmd;
    *cmd.mutable_board() = makeBoardDocument( *board );
    cmd.set_source( "/Phase1/" );
    cmd.set_dry_run( true );

    kiapi::backplane::ReplicateLayoutResponse resp;
    API_RESULT res = callReplicate( handler, cmd, &resp );
    BOOST_REQUIRE( res.has_value() );

    BOOST_CHECK( resp.dry_run() );
    BOOST_CHECK( resp.all_succeeded() );
    BOOST_CHECK_EQUAL( resp.succeeded_count(), 1 );
    BOOST_REQUIRE_EQUAL( resp.results_size(), 1 );
    BOOST_CHECK_EQUAL( resp.results( 0 ).matched_components_size(), 2 );

    // Board was not modified
    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), q2Before );
    BOOST_CHECK_EQUAL( board->Tracks().size(), tracksBefore );
    BOOST_CHECK( !m_context->IsContentModified() );
}


BOOST_AUTO_TEST_CASE( ReplicateByRuleAreaAnchorGroupAndLink )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );

    PHASE_CHANNEL ph1 = addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0,
                                  VECTOR2I( mm( 26 ), mm( 30 ) ), 0.0 );
    // Place Q2 rotated 180 deg at (60, 40) mm; R2 is unplaced nearby.
    PHASE_CHANNEL ph2 = addPhase( board, 2, gnd, VECTOR2I( mm( 60 ), mm( 40 ) ), 180.0,
                                  VECTOR2I( mm( 65 ), mm( 50 ) ), 0.0 );

    addTrack( board, VECTOR2I( mm( 21 ), mm( 30 ) ), VECTOR2I( mm( 25 ), mm( 30 ) ), F_Cu, ph1.sw );
    addSilkLine( board, VECTOR2I( mm( 21 ), mm( 29 ) ), VECTOR2I( mm( 25 ), mm( 29 ) ) );

    ZONE* ra1 = addPlacementRuleArea( board, wxS( "RA_Ph1" ), wxS( "/Phase1/" ),
                                      VECTOR2I( mm( 15 ), mm( 25 ) ), VECTOR2I( mm( 32 ), mm( 35 ) ) );
    ZONE* ra2 = addPlacementRuleArea( board, wxS( "RA_Ph2" ), wxS( "/Phase2/" ),
                                      VECTOR2I( mm( 50 ), mm( 35 ) ), VECTOR2I( mm( 72 ), mm( 55 ) ) );

    board->BuildConnectivity();

    API_HANDLER_PCB                   handler( m_context );
    kiapi::backplane::ReplicateLayout cmd;
    *cmd.mutable_board() = makeBoardDocument( *board );
    cmd.set_source( "RA_Ph1" );
    // Empty targets -> auto-discovers RA_Ph2
    cmd.set_anchor_reference( "Q1" );
    cmd.set_group_items( true );
    cmd.set_link_areas( true );
    cmd.set_copy_drawings( true );

    kiapi::backplane::ReplicateLayoutResponse resp;
    API_RESULT res = callReplicate( handler, cmd, &resp );
    BOOST_REQUIRE_MESSAGE( res.has_value(),
                           ( res.has_value() ? std::string() : res.error().error_message() ) );

    BOOST_CHECK( resp.all_succeeded() );
    BOOST_CHECK_EQUAL( resp.resolved_source_kind(), kiapi::backplane::RCK_RULE_AREA );
    BOOST_REQUIRE_EQUAL( resp.results_size(), 1 );
    BOOST_CHECK_EQUAL( resp.results( 0 ).target(), "RA_Ph2" );
    BOOST_CHECK_GE( resp.results( 0 ).drawings_created(), 1 );

    // Anchored on Q2 at (60, 40) rotated 180 deg: R1 was (+6, 0) from Q1, so R2 lands at (-6, 0) = (54, 40)!
    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), VECTOR2I( mm( 60 ), mm( 40 ) ) );
    BOOST_CHECK_EQUAL( ph2.r->GetPosition(), VECTOR2I( mm( 54 ), mm( 40 ) ) );
    BOOST_CHECK_CLOSE( ph2.r->GetOrientationDegrees(), 180.0, 0.01 );

    // Both rule areas are now linked in the same link set
    BOOST_CHECK( ra1->GetLinkSet() != niluuid );
    BOOST_CHECK_EQUAL( ra1->GetLinkSet().AsStdString(), ra2->GetLinkSet().AsStdString() );

    // Target items were grouped
    BOOST_CHECK( ph2.q->GetParentGroup() != nullptr );
    BOOST_CHECK_EQUAL( ph2.q->GetParentGroup(), ph2.r->GetParentGroup() );
}


BOOST_AUTO_TEST_CASE( ReplicateTopologyMismatchReportsDiagnostics )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );

    addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0, VECTOR2I( mm( 26 ), mm( 30 ) ), 0.0 );
    PHASE_CHANNEL ph2 = addPhase( board, 2, gnd, VECTOR2I( mm( 80 ), mm( 30 ) ), 0.0,
                                  VECTOR2I( mm( 86 ), mm( 30 ) ), 0.0 );
    // PhaseBad has an extra third footprint, so topology cannot match Phase1
    addPhase( board, 3, gnd, VECTOR2I( mm( 140 ), mm( 30 ) ), 0.0, VECTOR2I( mm( 146 ), mm( 30 ) ), 0.0 );
    addTwoPadFootprint( board, wxS( "C3" ), LIB_ID( wxS( "TestLib" ), wxS( "CAP_2P" ) ),
                        wxS( "/Phase3/" ), VECTOR2I( mm( 150 ), mm( 30 ) ), 0.0, gnd, gnd );

    board->BuildConnectivity();

    API_HANDLER_PCB                   handler( m_context );
    kiapi::backplane::ReplicateLayout cmd;
    *cmd.mutable_board() = makeBoardDocument( *board );
    cmd.set_source( "Phase1" );

    auto* tOk = cmd.add_targets();
    tOk->set_name( "Phase2" );
    tOk->mutable_offset()->set_x_nm( mm( 20 ) );
    tOk->mutable_offset()->set_y_nm( 0 );

    cmd.add_targets()->set_name( "Phase3" );

    kiapi::backplane::ReplicateLayoutResponse resp;
    API_RESULT res = callReplicate( handler, cmd, &resp );
    BOOST_REQUIRE( res.has_value() );

    BOOST_CHECK( !resp.all_succeeded() );
    BOOST_CHECK_EQUAL( resp.succeeded_count(), 1 );
    BOOST_CHECK_EQUAL( resp.failed_count(), 1 );
    BOOST_REQUIRE_EQUAL( resp.results_size(), 2 );

    BOOST_CHECK( resp.results( 0 ).ok() );
    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), VECTOR2I( mm( 40 ), mm( 30 ) ) );

    BOOST_CHECK( !resp.results( 1 ).ok() );
    BOOST_CHECK( !resp.results( 1 ).error_message().empty() );
    BOOST_CHECK_GE( resp.results( 1 ).mismatch_reasons_size(), 1 );
}


BOOST_AUTO_TEST_CASE( ReplicateValidationErrors )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );
    addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0, VECTOR2I( mm( 26 ), mm( 30 ) ), 0.0 );
    addPhase( board, 2, gnd, VECTOR2I( mm( 60 ), mm( 30 ) ), 0.0, VECTOR2I( mm( 66 ), mm( 30 ) ), 0.0 );

    API_HANDLER_PCB handler( m_context );

    // Missing board
    {
        kiapi::backplane::ReplicateLayout cmd;
        cmd.set_source( "Phase1" );
        API_RESULT res = callReplicate( handler, cmd, nullptr );
        BOOST_CHECK( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // Unknown source channel
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( "NoSuchPhase" );
        API_RESULT res = callReplicate( handler, cmd, nullptr );
        BOOST_CHECK( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // Anchor not in source channel
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( "Phase1" );
        cmd.set_anchor_reference( "Q2" );
        API_RESULT res = callReplicate( handler, cmd, nullptr );
        BOOST_CHECK( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // All copy flags disabled without dry_run
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( "Phase1" );
        cmd.set_copy_placement( false );
        cmd.set_copy_tracks( false );
        cmd.set_copy_zones( false );
        cmd.set_copy_drawings( false );
        API_RESULT res = callReplicate( handler, cmd, nullptr );
        BOOST_CHECK( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // Duplicate target
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( "Phase1" );
        cmd.add_targets()->set_name( "Phase2" );
        cmd.add_targets()->set_name( "/Phase2/" );
        API_RESULT res = callReplicate( handler, cmd, nullptr );
        BOOST_CHECK( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }
}


BOOST_AUTO_TEST_CASE( ReplicateJoinsOpenClientCommitAndRevertsOnDrop )
{
    BOARD*        board = makeSyntheticBoard();
    NETINFO_ITEM* gnd = addNet( board, wxS( "GND" ) );

    addPhase( board, 1, gnd, VECTOR2I( mm( 20 ), mm( 30 ) ), 0.0, VECTOR2I( mm( 26 ), mm( 30 ) ), 0.0 );
    PHASE_CHANNEL ph2 = addPhase( board, 2, gnd, VECTOR2I( mm( 100 ), mm( 100 ) ), 0.0,
                                  VECTOR2I( mm( 105 ), mm( 100 ) ), 0.0 );
    const VECTOR2I origQ2 = ph2.q->GetPosition();

    API_HANDLER_PCB handler( m_context );

    // BeginCommit
    kiapi::common::commands::BeginCommit beginCmd;
    kiapi::common::ApiRequest            beginReq;
    beginReq.mutable_header()->set_client_name( "kicad.qa.tx" );
    beginReq.mutable_message()->PackFrom( beginCmd );
    API_RESULT beginRes = handler.Handle( beginReq );
    BOOST_REQUIRE( beginRes.has_value() );

    kiapi::common::commands::BeginCommitResponse beginOut;
    BOOST_REQUIRE( beginRes->message().UnpackTo( &beginOut ) );

    // ReplicateLayout inside open commit
    kiapi::backplane::ReplicateLayout cmd;
    *cmd.mutable_board() = makeBoardDocument( *board );
    cmd.set_source( "Phase1" );
    auto* t2 = cmd.add_targets();
    t2->set_name( "Phase2" );
    t2->mutable_offset()->set_x_nm( mm( 20 ) );
    t2->mutable_offset()->set_y_nm( 0 );

    kiapi::backplane::ReplicateLayoutResponse resp;
    API_RESULT repRes = callReplicate( handler, cmd, &resp, "kicad.qa.tx" );
    BOOST_REQUIRE( repRes.has_value() );
    BOOST_CHECK( resp.all_succeeded() );
    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), VECTOR2I( mm( 40 ), mm( 30 ) ) );

    // Drop the open commit -> Q2 must revert to its original position
    kiapi::common::commands::EndCommit endCmd;
    *endCmd.mutable_id() = beginOut.id();
    endCmd.set_action( kiapi::common::commands::CommitAction::CMA_DROP );
    kiapi::common::ApiRequest endReq;
    endReq.mutable_header()->set_client_name( "kicad.qa.tx" );
    endReq.mutable_message()->PackFrom( endCmd );
    API_RESULT endRes = handler.Handle( endReq );
    BOOST_REQUIRE( endRes.has_value() );

    BOOST_CHECK_EQUAL( ph2.q->GetPosition(), origQ2 );
}


BOOST_AUTO_TEST_CASE( ReplicateRealBoardVmeWren )
{
    BOARD* board = loadRealBoard( wxS( "vme-wren" ) );

    // Collect two io_driver.kicad_sch sheet paths from the real multi-channel board
    std::set<wxString> ioDriverSheets;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        if( fp->GetSheetfile() == wxS( "io_driver.kicad_sch" ) )
            ioDriverSheets.insert( fp->GetSheetname() );
    }

    BOOST_REQUIRE_GE( ioDriverSheets.size(), 2u );

    auto           it = ioDriverSheets.begin();
    const wxString srcSheet = *it++;
    const wxString dstSheet = *it;

    API_HANDLER_PCB handler( m_context );

    // Dry-run first
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( srcSheet.ToStdString() );
        cmd.set_source_kind( kiapi::backplane::RCK_SHEET );
        auto* tgt = cmd.add_targets();
        tgt->set_name( dstSheet.ToStdString() );
        tgt->set_kind( kiapi::backplane::RCK_SHEET );
        cmd.set_dry_run( true );

        kiapi::backplane::ReplicateLayoutResponse resp;
        API_RESULT res = callReplicate( handler, cmd, &resp );
        BOOST_REQUIRE_MESSAGE( res.has_value(),
                           ( res.has_value() ? std::string() : res.error().error_message() ) );
        BOOST_CHECK( resp.all_succeeded() );
        BOOST_CHECK_EQUAL( resp.succeeded_count(), 1 );
        BOOST_CHECK_GT( resp.results( 0 ).matched_components_size(), 0 );
    }

    // Real replication
    {
        kiapi::backplane::ReplicateLayout cmd;
        *cmd.mutable_board() = makeBoardDocument( *board );
        cmd.set_source( srcSheet.ToStdString() );
        cmd.set_source_kind( kiapi::backplane::RCK_SHEET );
        auto* tgt = cmd.add_targets();
        tgt->set_name( dstSheet.ToStdString() );
        tgt->set_kind( kiapi::backplane::RCK_SHEET );
        cmd.set_copy_placement( true );
        cmd.set_copy_tracks( true );
        cmd.set_copy_zones( true );

        kiapi::backplane::ReplicateLayoutResponse resp;
        API_RESULT res = callReplicate( handler, cmd, &resp );
        BOOST_REQUIRE_MESSAGE( res.has_value(),
                           ( res.has_value() ? std::string() : res.error().error_message() ) );
        BOOST_CHECK( resp.all_succeeded() );
        BOOST_CHECK_EQUAL( resp.succeeded_count(), 1 );
        BOOST_CHECK_GT( resp.results( 0 ).footprints_moved(), 0 );
    }
}


BOOST_AUTO_TEST_SUITE_END()
