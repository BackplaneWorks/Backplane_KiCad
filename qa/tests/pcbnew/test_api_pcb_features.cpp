// SPDX-License-Identifier: GPL-3.0-or-later
#include <boost/test/unit_test.hpp>
#include <qa_utils/wx_utils/unit_test_utils.h>
#include <api/api_handler_pcb.h>
#include <api/headless_pcb_context.h>
#include <api/backplane/multiboard.pb.h>
#include <api/backplane/openems.pb.h>
#include <api/backplane/rigid_flex.pb.h>
#include <board.h>
#include <board_structure.h>
#include <settings/settings_manager.h>

namespace
{
struct FEATURE_FIXTURE
{
    SETTINGS_MANAGER                      settings;
    std::shared_ptr<HEADLESS_PCB_CONTEXT> context;
    std::unique_ptr<API_HANDLER_PCB>      handler;
    FEATURE_FIXTURE()
    {
        settings.LoadProject( wxEmptyString );
        auto board = std::make_unique<BOARD>();
        board->SetFileName( "feature_ipc.kicad_pcb" );
        context = std::make_shared<HEADLESS_PCB_CONTEXT>( std::move( board ), &settings.Prj(), nullptr );
        handler = std::make_unique<API_HANDLER_PCB>( context );
    }

    template <typename Request>
    API_RESULT call( Request cmd )
    {
        cmd.mutable_board()->set_type( kiapi::common::types::DOCTYPE_PCB );
        cmd.mutable_board()->set_board_filename( "feature_ipc.kicad_pcb" );
        kiapi::common::ApiRequest req;
        req.mutable_header()->set_client_name( "kicad.qa" );
        BOOST_REQUIRE( req.mutable_message()->PackFrom( cmd ) );
        return handler->Handle( req );
    }
};
} // namespace

BOOST_FIXTURE_TEST_SUITE( PcbFeatureIpc, FEATURE_FIXTURE )

BOOST_AUTO_TEST_CASE( RejectMalformedZoneWithoutMutation )
{
    using namespace kiapi::backplane::rigid_flex;
    CreateStackupZone create;
    auto*             zone = create.mutable_zone();
    zone->set_kind( "flex" );
    zone->set_id( "flex" );
    zone->add_copper_layers( F_Cu );
    BOOST_CHECK( !call( create ).has_value() );
    auto              reply = call( GetRigidFlexState{} );
    RigidFlexResponse state;
    BOOST_REQUIRE( reply && reply->message().UnpackTo( &state ) );
    BOOST_CHECK_EQUAL( state.zones_size(), 0 );
    BOOST_CHECK( !state.enabled() );
}

BOOST_AUTO_TEST_CASE( PreviewIsIndependentOfDesignAngle )
{
    BOARD_STRUCTURE_BEND bend;
    bend.id = "b";
    bend.end = VECTOR2I( 0, 10000000 );
    bend.inner_radius_mm = 1;
    bend.angle_degrees = 90;
    std::map<std::string, double>     overrides{ { "b", 0.0 } };
    VECTOR3D                          p( -5, 5, 0 );
    std::vector<BOARD_STRUCTURE_BEND> bends{ bend };
    auto                              flat = BOARD_STRUCTURE::FoldPointMm( bends, p, 0.1, 0, 1, &overrides );
    BOOST_CHECK_SMALL( flat.z, 1e-8 );
    BOOST_CHECK_GT( std::abs( BOARD_STRUCTURE::FoldPointMm( bends, p, 0.1 ).z ), 1e-3 );
}

BOOST_AUTO_TEST_CASE( OpenEmsSettingsAndInvalidSweep )
{
    using namespace kiapi::backplane::openems;
    auto            reply = call( GetOpenEmsSettings{} );
    OpenEmsResponse result;
    BOOST_REQUIRE( reply && reply->message().UnpackTo( &result ) );
    BOOST_CHECK_GT( result.settings().points(), 0 );
    RunOpenEmsSim run;
    run.mutable_overrides()->set_points( 0 );
    BOOST_CHECK( !call( run ).has_value() );
}

BOOST_AUTO_TEST_CASE( MultiBoardEditsAreAtomic )
{
    using namespace kiapi::backplane::assembly;
    EditMultiBoard cmd;
    cmd.set_path( "test.kicad_mbsch" );
    cmd.set_source( "(kicad_mbsch)" );
    auto* edit = cmd.add_edits();
    edit->set_kind( "module" );
    edit->set_action( "create" );
    edit->set_id( "a" );
    edit->set_record( "(module a)" );
    auto               reply = call( cmd );
    MultiBoardResponse out;
    BOOST_REQUIRE( reply && reply->message().UnpackTo( &out ) );
    BOOST_CHECK_NE( out.source().find( "module" ), std::string::npos );
    cmd.set_source( out.source() );
    BOOST_CHECK( !call( cmd ).has_value() );
}
BOOST_AUTO_TEST_SUITE_END()
