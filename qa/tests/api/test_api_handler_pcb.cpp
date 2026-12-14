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

#include <api/api_server.h>
#include <memory>
#include <optional>
#include <set>
#include <vector>

#include <boost/test/unit_test.hpp>

#include <wx/filename.h>

#include <qa_utils/wx_utils/unit_test_utils.h>
#include <pcbnew_utils/board_test_utils.h>

#include <board.h>
#include <connectivity/connectivity_data.h>
#include <drc/drc_exclusion.h>
#include <drc/drc_item.h>
#include <drc/drc_rule.h>
#include <pcb_marker.h>
#include <settings/settings_manager.h>
#include <zone.h>
#include <zone_filler.h>
#include <footprint.h>
#include <pcb_field.h>
#include <pcb_track.h>
#include <pad.h>
#include <netclass.h>
#include <project/net_settings.h>
#include <board_design_settings.h>
#include <api/backplane/plan.pb.h>
#include <api/backplane/sketch_route.pb.h>
#include <api/backplane/optimize_tracks.pb.h>
#include <api/board/board_types.pb.h>

#include <api/api_handler_pcb.h>
#include <api/api_task_scheduler.h>
#include <api/headless_pcb_context.h>
#include <api/board/board_commands.pb.h>
#include <api/board/board_rules.pb.h>
#include <api/board/board_tasks.pb.h>
#include <api/common/commands/editor_commands.pb.h>
#include <api/common/envelope.pb.h>
#include <api/common/tasks.pb.h>
#include <api/common/types/base_types.pb.h>
#include <jobs/job_export_pcb_odb.h>


namespace
{

/// issue5830 is a four-copper-zone board with stable, human-readable zone UUIDs.
const wxString F_CU_ZONE   = wxS( "00000000-0000-0000-0000-00005c07d704" );
const wxString B_CU_ZONE   = wxS( "00000000-0000-0000-0000-00005c07d701" );
const wxString IN1_CU_ZONE = wxS( "00000000-0000-0000-0000-00005c07d707" );
const wxString IN2_CU_ZONE = wxS( "00000000-0000-0000-0000-00005c07d70a" );


struct API_HANDLER_PCB_FIXTURE
{
    SETTINGS_MANAGER                      m_settingsManager;
    std::unique_ptr<BOARD>                m_board;
    std::shared_ptr<HEADLESS_PCB_CONTEXT> m_context;

    // The context takes ownership of the board; the returned raw pointer lets the test inspect
    // zone state after the handler runs.
    BOARD* loadBoard( const wxString& aRelPath )
    {
        KI_TEST::LoadBoard( m_settingsManager, aRelPath, m_board );

        BOARD* board = m_board.get();
        m_context = std::make_shared<HEADLESS_PCB_CONTEXT>( std::move( m_board ),
                                                            &m_settingsManager.Prj(), nullptr );
        return board;
    }

    kiapi::common::ApiRequest makeRefillRequest( BOARD* aBoard, const std::vector<wxString>& aZoneIds ) const
    {
        kiapi::board::commands::RefillZones command;
        command.mutable_board()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
        command.mutable_board()->set_board_filename(
                wxFileName( aBoard->GetFileName() ).GetFullName().ToStdString() );

        for( const wxString& id : aZoneIds )
            command.add_zones()->set_value( id.ToStdString() );

        kiapi::common::ApiRequest request;
        request.mutable_header()->set_client_name( "kicad.qa" );
        BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

        return request;
    }

    ZONE* zoneByUuid( BOARD* aBoard, const wxString& aUuid ) const
    {
        for( ZONE* zone : aBoard->Zones() )
        {
            if( zone->m_Uuid.AsString() == aUuid )
                return zone;
        }

        return nullptr;
    }

    void unfillAll( BOARD* aBoard ) const
    {
        // Start from a clean slate so a positive IsFilled() result can only come from this fill
        for( ZONE* zone : aBoard->Zones() )
        {
            zone->UnFill();
            BOOST_REQUIRE( !zone->IsFilled() );
        }
    }
};


kiapi::common::ApiRequest makeBeginCommitRequest()
{
    // No header, so the pre-11.0 path assumes the PCB editor
    kiapi::common::commands::BeginCommit command;

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    return request;
}


kiapi::common::ApiRequest makeRevertRequest( BOARD* aBoard )
{
    kiapi::common::commands::RevertDocument command;
    command.mutable_document()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    command.mutable_document()->set_board_filename( wxFileName( aBoard->GetFileName() ).GetFullName().ToStdString() );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    return request;
}


kiapi::common::types::DocumentSpecifier makeBoardDocument( const BOARD& aBoard )
{
    kiapi::common::types::DocumentSpecifier document;
    document.set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    document.set_board_filename( wxFileName( aBoard.GetFileName() ).GetFullName().ToStdString() );

    return document;
}


kiapi::common::ApiRequest makeStartRefillZonesTaskRequest(
        const BOARD& aBoard, const std::vector<wxString>& aZoneIds = {} )
{
    kiapi::board::tasks::StartRefillZonesTask command;
    *command.mutable_board() = makeBoardDocument( aBoard );

    for( const wxString& id : aZoneIds )
        command.add_zones()->set_value( id.ToStdString() );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    return request;
}


kiapi::common::ApiRequest makeStartDrcTaskRequest( const BOARD& aBoard, bool aTestSchematicParity = false,
                                                   bool aRequireZonesFilled = false )
{
    kiapi::board::tasks::StartDrcTask command;
    *command.mutable_board() = makeBoardDocument( aBoard );
    command.set_test_schematic_parity( aTestSchematicParity );
    command.set_require_zones_filled( aRequireZonesFilled );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    return request;
}


kiapi::common::ApiRequest makeGetDrcTaskResultRequest( const std::string& aToken )
{
    kiapi::board::tasks::GetDrcTaskResult command;
    command.mutable_token()->set_value( aToken );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    return request;
}

} // namespace


BOOST_FIXTURE_TEST_SUITE( ApiHandlerPcb, API_HANDLER_PCB_FIXTURE )


BOOST_AUTO_TEST_CASE( OdbJobRequestMapsVariants )
{
    using PACKAGING = JOB_EXPORT_PCB_ODB::VARIANT_PACKAGING;
    kiapi::board::jobs::RunBoardJobExportODB request;
    request.add_variant_names( "var1" );
    request.add_variant_names( "var2" );
    request.set_variant( "legacy" );
    request.set_variant_packaging( kiapi::board::jobs::ODBVP_COMBINED );
    request.set_manufacturer_part_number_column( "MPN" );
    JOB_EXPORT_PCB_ODB job;
    ApplyOdbJobRequest( request, job );
    BOOST_REQUIRE_EQUAL( job.m_variantNames.size(), 2u );
    BOOST_CHECK_EQUAL( job.m_variantNames[0], wxS( "var1" ) );
    BOOST_CHECK_EQUAL( job.m_variantNames[1], wxS( "var2" ) );
    BOOST_CHECK( job.m_variantPackaging == PACKAGING::COMBINED );
    BOOST_CHECK_EQUAL( job.m_colMfgPn, wxString( wxS( "MPN" ) ) );

    kiapi::board::jobs::RunBoardJobExportODB legacyRequest;
    legacyRequest.set_variant( "legacy" );
    JOB_EXPORT_PCB_ODB legacyJob;
    ApplyOdbJobRequest( legacyRequest, legacyJob );
    BOOST_REQUIRE_EQUAL( legacyJob.m_variantNames.size(), 1u );
    BOOST_CHECK_EQUAL( legacyJob.m_variantNames[0], wxS( "legacy" ) );
    BOOST_CHECK( legacyJob.m_variantPackaging == PACKAGING::SEPARATE );
}


BOOST_AUTO_TEST_CASE( OdbJobRequestMapsExportOptions )
{
    kiapi::board::jobs::RunBoardJobExportODB request;
    request.set_origin( kiapi::board::jobs::ODBO_GRID );
    request.set_product_name( "board product" );
    request.mutable_content()->set_data_set( kiapi::board::jobs::FDS_ASSEMBLY );
    request.mutable_content()->set_sections( "KP" );
    request.mutable_content()->set_net_names( kiapi::board::jobs::FNNP_ANONYMIZE );

    JOB_EXPORT_PCB_ODB job;
    ApplyOdbJobRequest( request, job );
    BOOST_CHECK( job.m_origin == JOB_EXPORT_PCB_ODB::ORIGIN::GRID );
    BOOST_CHECK_EQUAL( job.m_productName, wxString( wxS( "board product" ) ) );
    BOOST_CHECK( job.m_dataSet == JOB_EXPORT_PCB_FAB::DATA_SET::ASSEMBLY );
    BOOST_REQUIRE( job.m_sections );
    BOOST_CHECK_EQUAL( *job.m_sections, wxString( wxS( "KP" ) ) );
    BOOST_CHECK( job.m_netNames == JOB_EXPORT_PCB_FAB::NET_NAMES::ANONYMIZE );

    kiapi::board::jobs::RunBoardJobExportODB legacy;
    JOB_EXPORT_PCB_ODB                       defaultJob;
    ApplyOdbJobRequest( legacy, defaultJob );
    BOOST_CHECK( defaultJob.m_origin == JOB_EXPORT_PCB_ODB::ORIGIN::ABSOLUTE_COORDS );
    BOOST_CHECK( defaultJob.m_dataSet == JOB_EXPORT_PCB_FAB::DATA_SET::USERDEF );
    BOOST_CHECK( defaultJob.m_netNames == JOB_EXPORT_PCB_FAB::NET_NAMES::INCLUDE );
}


BOOST_AUTO_TEST_CASE( RefillZonesSubset )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    API_HANDLER_PCB           handler( m_context );
    kiapi::common::ApiRequest request = makeRefillRequest( board, { F_CU_ZONE, IN1_CU_ZONE } );
    API_RESULT                result = handler.Handle( request );

    if( !result.has_value() )
    {
        BOOST_FAIL( "RefillZones returned status " << result.error().status() << ": "
                                                    << result.error().error_message() );
    }

    BOOST_CHECK_EQUAL( result->status().status(), kiapi::common::ApiStatusCode::AS_OK );

    ZONE* fCu   = zoneByUuid( board, F_CU_ZONE );
    ZONE* bCu   = zoneByUuid( board, B_CU_ZONE );
    ZONE* in1Cu = zoneByUuid( board, IN1_CU_ZONE );
    ZONE* in2Cu = zoneByUuid( board, IN2_CU_ZONE );

    BOOST_REQUIRE( fCu && bCu && in1Cu && in2Cu );

    // Exactly the requested zones must be filled; the others must be untouched.
    BOOST_CHECK( fCu->IsFilled() );
    BOOST_CHECK( in1Cu->IsFilled() );
    BOOST_CHECK( !bCu->IsFilled() );
    BOOST_CHECK( !in2Cu->IsFilled() );
}


BOOST_AUTO_TEST_CASE( RefillZonesSubsetRebuildsConnectivity )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    // Baseline ratsnest with every zone empty; the GND planes are unfilled so their pads still
    // ratsnest together.
    board->BuildConnectivity();
    const unsigned baseline = board->GetConnectivity()->GetUnconnectedCount( false );
    BOOST_REQUIRE_MESSAGE( baseline > 0, "expected an unconnected baseline with zones empty" );

    API_HANDLER_PCB           handler( m_context );
    kiapi::common::ApiRequest request = makeRefillRequest( board, { F_CU_ZONE, IN1_CU_ZONE } );
    API_RESULT                result = handler.Handle( request );

    if( !result.has_value() )
    {
        BOOST_FAIL( "RefillZones returned status " << result.error().status() << ": "
                                                    << result.error().error_message() );
    }

    const unsigned afterFill = board->GetConnectivity()->GetUnconnectedCount( false );

    // Filling the GND planes bridges GND pads that previously ratsnested, so the unconnected
    // count drops.  Push cleared the ratsnest, so if the handler skipped the connectivity
    // rebuild this would read zero instead of the reduced-but-nonzero count.
    BOOST_CHECK_MESSAGE( afterFill > 0, "connectivity was cleared, not rebuilt, after the fill" );
    BOOST_CHECK_MESSAGE( afterFill < baseline,
                         "filling the GND planes should reduce the unconnected count ("
                                 << afterFill << " vs baseline " << baseline << ")" );
}


BOOST_AUTO_TEST_CASE( RefillZonesAllHeadless )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    API_HANDLER_PCB           handler( m_context );
    kiapi::common::ApiRequest request = makeRefillRequest( board, {} );
    API_RESULT                result = handler.Handle( request );

    if( !result.has_value() )
    {
        BOOST_FAIL( "RefillZones returned status " << result.error().status() << ": "
                                                    << result.error().error_message() );
    }

    BOOST_CHECK_EQUAL( result->status().status(), kiapi::common::ApiStatusCode::AS_OK );

    // With no frame the empty-zones request must fill everything synchronously
    for( ZONE* zone : board->Zones() )
        BOOST_CHECK_MESSAGE( zone->IsFilled(), "zone " << zone->m_Uuid.AsStdString() << " not filled" );
}


BOOST_AUTO_TEST_CASE( RefillZonesUnknownIdRejected )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB           handler( m_context );
    kiapi::common::ApiRequest request =
            makeRefillRequest( board, { wxS( "deadbeef-0000-0000-0000-000000000000" ) } );
    API_RESULT                result = handler.Handle( request );

    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


// RevertDocument reloads the board, freeing every item an in-flight client commit points at.
// The handler must refuse with AS_BUSY while a commit is open, or the pointers dangle
// (use-after-free). Latent UAF found via #24803.
BOOST_AUTO_TEST_CASE( RevertDocumentRejectedWithOpenCommit )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    // Open a client transaction, as a client staging edits would
    kiapi::common::ApiRequest beginRequest = makeBeginCommitRequest();
    BOOST_REQUIRE( handler.Handle( beginRequest ).has_value() );

    kiapi::common::ApiRequest request = makeRevertRequest( board );
    API_RESULT                result = handler.Handle( request );

    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BUSY );
    BOOST_CHECK( result.error().error_message().find( "commit" ) != std::string::npos );
}


// With no open commit the guard passes; the reload then needs a running editor, so a headless
// handler reports AS_UNIMPLEMENTED. This confirms the guard does not reject the normal path.
BOOST_AUTO_TEST_CASE( RevertDocumentWithoutCommitPassesGuard )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB           handler( m_context );
    kiapi::common::ApiRequest request = makeRevertRequest( board );
    API_RESULT                result = handler.Handle( request );

    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


/*
 * Long-running API tasks: StartRefillZonesTask must fill the requested zones via the task
 * scheduler and report COMPLETED; StartDrcTask must run DRC headlessly and produce a result
 * retrievable through GetDrcTaskResult.
 */

BOOST_AUTO_TEST_CASE( StartRefillZonesTaskCompletes )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    API_HANDLER_PCB handler( m_context );

    kiapi::board::tasks::StartRefillZonesTask command;
    command.mutable_board()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    command.mutable_board()->set_board_filename(
            wxFileName( board->GetFileName() ).GetFullName().ToStdString() );
    command.add_zones()->set_value( F_CU_ZONE.ToStdString() );
    command.add_zones()->set_value( IN1_CU_ZONE.ToStdString() );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    API_RESULT result = handler.Handle( request );

    BOOST_REQUIRE( result.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( result->message().UnpackTo( &response ) );
    BOOST_REQUIRE( !response.token().value().empty() );

    // No event loop here: drain the scheduler synchronously until the task finishes
    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_COMPLETED );

    ZONE* fCu   = zoneByUuid( board, F_CU_ZONE );
    ZONE* in1Cu = zoneByUuid( board, IN1_CU_ZONE );
    ZONE* bCu   = zoneByUuid( board, B_CU_ZONE );

    BOOST_REQUIRE( fCu && in1Cu && bCu );
    BOOST_CHECK( fCu->IsFilled() );
    BOOST_CHECK( in1Cu->IsFilled() );
    BOOST_CHECK( !bCu->IsFilled() );
}


BOOST_AUTO_TEST_CASE( StartRefillZonesTaskUnknownIdRejected )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    kiapi::board::tasks::StartRefillZonesTask command;
    command.mutable_board()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    command.mutable_board()->set_board_filename(
            wxFileName( board->GetFileName() ).GetFullName().ToStdString() );
    command.add_zones()->set_value( "deadbeef-0000-0000-0000-000000000000" );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    API_RESULT result = handler.Handle( request );

    // Validation happens at request time, before any task starts
    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


BOOST_AUTO_TEST_CASE( StartRefillZonesTaskEmptyListFillsAllZones )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    API_HANDLER_PCB handler( m_context );

    // An empty zone list means "all zones", matching the synchronous RefillZones command
    kiapi::common::ApiRequest request = makeStartRefillZonesTaskRequest( *board );
    API_RESULT result = handler.Handle( request );
    BOOST_REQUIRE( result.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( result->message().UnpackTo( &response ) );
    BOOST_REQUIRE( !response.token().value().empty() );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_COMPLETED );

    for( ZONE* zone : board->Zones() )
    {
        if( !zone->GetIsRuleArea() )
            BOOST_CHECK_MESSAGE( zone->IsFilled(), "zone " << zone->GetZoneName() << " was not filled" );
    }

    // Headless contexts track modification themselves; the task must report it like the
    // synchronous command so clients know the board needs saving.
    kiapi::common::commands::GetDocumentModifiedState stateCommand;
    *stateCommand.mutable_document() = makeBoardDocument( *board );

    kiapi::common::ApiRequest stateRequest;
    stateRequest.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( stateRequest.mutable_message()->PackFrom( stateCommand ) );

    API_RESULT stateResult = handler.Handle( stateRequest );
    BOOST_REQUIRE( stateResult.has_value() );

    kiapi::common::commands::GetDocumentModifiedStateResponse state;
    BOOST_REQUIRE( stateResult->message().UnpackTo( &state ) );
    BOOST_CHECK_EQUAL( state.state(), kiapi::common::commands::DMS_MODIFIED );
}


BOOST_AUTO_TEST_CASE( StartDrcTaskCompletesWithResults )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    kiapi::board::tasks::StartDrcTask command;
    command.mutable_board()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
    command.mutable_board()->set_board_filename(
            wxFileName( board->GetFileName() ).GetFullName().ToStdString() );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    API_RESULT result = handler.Handle( request );
    BOOST_REQUIRE( result.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( result->message().UnpackTo( &response ) );
    BOOST_REQUIRE( !response.token().value().empty() );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_COMPLETED );

    // Fetch the result via a GetDrcTaskResult request, like a real client
    kiapi::board::tasks::GetDrcTaskResult resultRequest;
    resultRequest.mutable_token()->set_value( response.token().value() );

    kiapi::common::ApiRequest resultApiRequest;
    resultApiRequest.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( resultApiRequest.mutable_message()->PackFrom( resultRequest ) );

    API_RESULT resultResponse = handler.Handle( resultApiRequest );
    BOOST_REQUIRE( resultResponse.has_value() );

    kiapi::board::tasks::DrcTaskResult drcResult;
    BOOST_REQUIRE( resultResponse->message().UnpackTo( &drcResult ) );

    // issue5830 has unfilled zones and minimal clearances: DRC must find violations, and
    // the run must have produced board markers retrievable via the standard item API
    BOOST_CHECK_GT( drcResult.violations_size(), 0 );
    BOOST_CHECK_EQUAL( board->Markers().size(), drcResult.violations_size() );

    // Each violation entry must carry a description and a valid error type
    for( const kiapi::board::DrcMarker& violation : drcResult.violations() )
    {
        BOOST_CHECK( !violation.description().empty() );
        BOOST_CHECK( violation.error_type() != kiapi::board::DrcErrorType::DRCET_UNKNOWN );
    }
}


BOOST_AUTO_TEST_CASE( GetDrcTaskResultRejectsUnknownToken )
{
    loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    kiapi::board::tasks::GetDrcTaskResult resultRequest;
    resultRequest.mutable_token()->set_value( "deadbeef-0000-0000-0000-000000000000" );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( resultRequest ) );

    API_RESULT result = handler.Handle( request );

    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


BOOST_AUTO_TEST_CASE( StartDrcTaskRequiresFilledZones )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    auto makeStartRequest = [&]() -> kiapi::common::ApiRequest
    {
        kiapi::board::tasks::StartDrcTask command;
        command.mutable_board()->set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
        command.mutable_board()->set_board_filename(
                wxFileName( board->GetFileName() ).GetFullName().ToStdString() );
        command.set_require_zones_filled( true );

        kiapi::common::ApiRequest request;
        request.mutable_header()->set_client_name( "kicad.qa" );
        BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );
        return request;
    };

    // Stale zones: unfill everything; the task must refuse to run DRC
    unfillAll( board );

    kiapi::common::ApiRequest request = makeStartRequest();
    API_RESULT result = handler.Handle( request );
    BOOST_REQUIRE( result.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( result->message().UnpackTo( &response ) );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_FAILED );
    BOOST_CHECK( status->error_message().find( "zone" ) != std::string::npos );

    // Filled zones: the task must now run
    for( ZONE* zone : board->Zones() )
    {
        if( !zone->GetIsRuleArea() )
        {
            ZONE_FILLER filler( board, nullptr );
            std::vector<ZONE*> toFill = { zone };
            BOOST_REQUIRE( filler.Fill( toFill ) );
        }
    }

    kiapi::common::ApiRequest request2 = makeStartRequest();
    API_RESULT result2 = handler.Handle( request2 );
    BOOST_REQUIRE( result2.has_value() );

    kiapi::common::tasks::StartTaskResponse response2;
    BOOST_REQUIRE( result2->message().UnpackTo( &response2 ) );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status2 = API_TASK_SCHEDULER::Instance().GetStatus( response2.token().value() );
    BOOST_REQUIRE( status2.has_value() );
    BOOST_CHECK_EQUAL( status2->state(), kiapi::common::tasks::TS_COMPLETED );
}


BOOST_AUTO_TEST_CASE( GetDrcTaskResultOnFailedTaskReturnsInternalError )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    unfillAll( board );

    API_HANDLER_PCB handler( m_context );

    kiapi::common::ApiRequest startRequest =
            makeStartDrcTaskRequest( *board, false, true /* requireFilledZones */ );
    API_RESULT start = handler.Handle( startRequest );
    BOOST_REQUIRE( start.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( start->message().UnpackTo( &response ) );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_FAILED );

    kiapi::common::ApiRequest resultRequest =
            makeGetDrcTaskResultRequest( response.token().value() );
    API_RESULT result = handler.Handle( resultRequest );
    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_INTERNAL_ERROR );
    BOOST_CHECK( result.error().error_message().find( "zone" ) != std::string::npos );
}


BOOST_AUTO_TEST_CASE( StartDrcTaskWithParityWithoutKiwayFails )
{
    BOARD* board = loadBoard( wxS( "via_off_center" ) );

    // The QA loader reads boards from a stream, which leaves the board without a file name.
    // Set it so the parity lookup finds the schematic next to this board and reaches the
    // kiface step; the headless test context has no KIWAY.
    board->SetFileName( wxString::FromUTF8( KI_TEST::GetPcbnewTestDataDir() )
                        + wxS( "via_off_center.kicad_pcb" ) );

    API_HANDLER_PCB handler( m_context );

    kiapi::common::ApiRequest startRequest =
            makeStartDrcTaskRequest( *board, true /* testFootprints */, false );
    API_RESULT start = handler.Handle( startRequest );
    BOOST_REQUIRE( start.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( start->message().UnpackTo( &response ) );

    API_TASK_SCHEDULER::Instance().Pump();

    auto status = API_TASK_SCHEDULER::Instance().GetStatus( response.token().value() );
    BOOST_REQUIRE( status.has_value() );
    BOOST_CHECK_EQUAL( status->state(), kiapi::common::tasks::TS_FAILED );
    BOOST_CHECK_MESSAGE( status->error_message().find( "parity tests" ) != std::string::npos,
                         "unexpected error: " << status->error_message() );
}


BOOST_AUTO_TEST_CASE( StartTaskWhileAnotherIsRunningIsRejected )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    kiapi::common::ApiRequest startRequest = makeStartDrcTaskRequest( *board );
    API_RESULT first = handler.Handle( startRequest );
    BOOST_REQUIRE( first.has_value() );

    kiapi::common::tasks::StartTaskResponse response;
    BOOST_REQUIRE( first->message().UnpackTo( &response ) );
    BOOST_REQUIRE( !response.token().value().empty() );

    // The DRC run event has not been pumped, so the task is still running
    kiapi::common::ApiRequest secondRequest =
            makeStartRefillZonesTaskRequest( *board, { F_CU_ZONE } );
    API_RESULT second = handler.Handle( secondRequest );
    BOOST_REQUIRE( !second.has_value() );
    BOOST_CHECK_EQUAL( second.error().status(), kiapi::common::ApiStatusCode::AS_BUSY );

    // Result queries are served during a task, but report that it is not finished yet
    kiapi::common::ApiRequest runningRequest =
            makeGetDrcTaskResultRequest( response.token().value() );
    API_RESULT runningResult = handler.Handle( runningRequest );
    BOOST_REQUIRE( !runningResult.has_value() );
    BOOST_CHECK_EQUAL( runningResult.error().status(), kiapi::common::ApiStatusCode::AS_BUSY );

    API_TASK_SCHEDULER::Instance().Pump();

    kiapi::common::ApiRequest finishedRequest =
            makeGetDrcTaskResultRequest( response.token().value() );
    API_RESULT finishedResult = handler.Handle( finishedRequest );
    BOOST_REQUIRE( finishedResult.has_value() );
}


BOOST_AUTO_TEST_CASE( TaskQueriesAllowedDuringTask )
{
    loadBoard( wxS( "issue5830" ) );

    API_HANDLER_PCB handler( m_context );

    // Status/result retrieval is safe while a task runs
    BOOST_CHECK( handler.AllowsDuringTask( std::string( kiapi::board::tasks::GetDrcTaskResult().GetTypeName() ) ) );

    // Starting or mutating commands is not
    BOOST_CHECK( !handler.AllowsDuringTask( std::string( kiapi::board::tasks::StartDrcTask().GetTypeName() ) ) );
    BOOST_CHECK( !handler.AllowsDuringTask( std::string( kiapi::board::tasks::StartRefillZonesTask().GetTypeName() ) ) );
    BOOST_CHECK( !handler.AllowsDuringTask( std::string( kiapi::common::commands::GetItems().GetTypeName() ) ) );

    // What a running task serves is the server's explicit read allow-list: it holds every query a
    // handler allows during a task, and nothing that starts or changes anything
    BOOST_CHECK( KICAD_API_SERVER::IsReadServedDuringTask(
            std::string( kiapi::board::tasks::GetDrcTaskResult().GetTypeName() ) ) );
    BOOST_CHECK( KICAD_API_SERVER::IsReadServedDuringTask( "kiapi.common.tasks.GetTaskStatus" ) );
    BOOST_CHECK( KICAD_API_SERVER::IsReadServedDuringTask( "kiapi.backplane.embed.GetMarkers" ) );

    for( const char* change : { "kiapi.board.tasks.StartDrcTask", "kiapi.board.tasks.StartRefillZonesTask",
                                "kiapi.common.commands.GetItems", "kiapi.common.commands.CreateItems",
                                "kiapi.common.commands.DeleteItems", "kiapi.common.commands.BeginCommit",
                                "kiapi.common.commands.RunAction", "kiapi.common.commands.SaveDocument",
                                "kiapi.backplane.embed.ShowFrame", "kiapi.backplane.embed.SetHostMarkers",
                                "kiapi.backplane.embed.RunChecks", "kiapi.backplane.plan.ApprovePlan" } )
    {
        BOOST_CHECK_MESSAGE( !KICAD_API_SERVER::IsReadServedDuringTask( change ), change );
    }

    // GetPlan is a read as stored; with `derived` it builds the audit from connectivity
    google::protobuf::Any                 any;
    kiapi::backplane::plan::GetPlan       getPlan;
    const std::string                     planType( getPlan.GetTypeName() );

    any.PackFrom( getPlan );
    BOOST_CHECK( KICAD_API_SERVER::IsReadServedDuringTask( planType, any ) );
    getPlan.set_derived( true );
    any.PackFrom( getPlan );
    BOOST_CHECK( !KICAD_API_SERVER::IsReadServedDuringTask( planType, any ) );
    BOOST_CHECK( !KICAD_API_SERVER::IsReadServedDuringTask( planType ) );
}


BOOST_AUTO_TEST_CASE( DrcExclusionDropsMarkerReportFields )
{
    BOARD* board = loadBoard( wxS( "issue5830" ) );

    std::shared_ptr<DRC_ITEM> drcItem = DRC_ITEM::Create( DRCE_CLEARANCE );
    drcItem->SetItems( KIID( "12345678-1234-1234-1234-123456789abc" ),
                       KIID( "87654321-4321-4321-4321-cba987654321" ) );

    DRC_RULE rule( wxS( "custom clearance" ) );
    drcItem->SetViolatingRule( &rule );

    PCB_MARKER* marker = new PCB_MARKER( drcItem, VECTOR2I( 1000, 1000 ) );
    board->Add( marker );
    marker->SetExcluded( true, "Test exclusion comment" );

    kiapi::board::DrcMarker msg;
    PCB_MARKER::ToProto( msg, *marker );
    BOOST_CHECK_EQUAL( msg.violating_rule(), "custom clearance" );
    BOOST_CHECK( !msg.description().empty() );
    BOOST_CHECK( msg.excluded() );

    DRC_EXCLUSION exclusion = DRC_EXCLUSION::FromMarker( *marker );
    const kiapi::board::DrcMarker& canonical = exclusion.ToProto().marker();

    BOOST_CHECK( canonical.violating_rule().empty() );
    BOOST_CHECK( canonical.description().empty() );
    BOOST_CHECK_EQUAL( canonical.severity(), kiapi::common::types::RuleSeverity::RS_UNKNOWN );
    BOOST_CHECK( !canonical.excluded() );

    // Canonicalization is stable across a proto round trip
    DRC_EXCLUSION roundTripped = DRC_EXCLUSION::FromProto( exclusion.ToProto() );
    BOOST_CHECK( roundTripped == exclusion );

    const kiapi::board::DrcMarker& roundTrippedMsg = roundTripped.ToProto().marker();
    BOOST_CHECK( roundTrippedMsg.violating_rule().empty() );
    BOOST_CHECK( roundTrippedMsg.description().empty() );
    BOOST_CHECK( !roundTrippedMsg.excluded() );
}


// A partial FootprintInstance update that sends only the Value text keeps the field's layer, place,
// size and visibility (repro 5 of the token benchmark: it reset them to F.SilkS, the origin and
// hidden); a whole field, as GetItems gives it, still replaces it.
BOOST_AUTO_TEST_CASE( PartialFootprintValueUpdateKeepsTheField )
{
    BOARD* board = loadBoard( wxS( "api_kitchen_sink" ) );

    FOOTPRINT* target = nullptr;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        if( fp->GetField( FIELD_T::VALUE )->GetLayer() != F_SilkS && fp->GetField( FIELD_T::VALUE )->IsVisible() )
        {
            target = fp;
            break;
        }
    }

    BOOST_REQUIRE_MESSAGE( target, "the board has a footprint with its Value off F.SilkS and shown" );

    const PCB_FIELD* before = target->GetField( FIELD_T::VALUE );
    PCB_LAYER_ID     layer = before->GetLayer();
    VECTOR2I         position = before->GetPosition();
    VECTOR2I         size = before->GetTextSize();
    KIID             id = target->m_Uuid;

    API_HANDLER_PCB handler( m_context );
    kiapi::common::ApiRequest beginRequest = makeBeginCommitRequest();
    API_RESULT                begun = handler.Handle( beginRequest );
    BOOST_REQUIRE( begun.has_value() );

    kiapi::common::commands::BeginCommitResponse commit;
    BOOST_REQUIRE( begun->message().UnpackTo( &commit ) );

    kiapi::common::commands::UpdateItems command;
    *command.mutable_header()->mutable_document() = makeBoardDocument( *board );

    kiapi::board::types::FootprintInstance partial;
    partial.mutable_id()->set_value( id.AsStdString() );
    partial.mutable_value_field()->mutable_text()->mutable_text()->set_text( "10k1" );
    command.add_items()->PackFrom( partial );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( command ) );

    API_RESULT result = handler.Handle( request );
    BOOST_REQUIRE_MESSAGE( result.has_value(), "UpdateItems failed" );

    kiapi::common::commands::UpdateItemsResponse response;
    BOOST_REQUIRE( result->message().UnpackTo( &response ) );
    BOOST_REQUIRE_EQUAL( response.updated_items_size(), 1 );
    BOOST_CHECK_EQUAL( response.updated_items( 0 ).status().code(), kiapi::common::commands::ISC_OK );

    // The change lands on the board when the commit is pushed
    kiapi::common::commands::EndCommit end;
    *end.mutable_id() = commit.id();
    end.set_action( kiapi::common::commands::CMA_COMMIT );
    kiapi::common::ApiRequest endRequest;
    endRequest.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( endRequest.mutable_message()->PackFrom( end ) );
    BOOST_REQUIRE_MESSAGE( handler.Handle( endRequest ).has_value(), "EndCommit failed" );

    FOOTPRINT* after = nullptr;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        if( fp->m_Uuid == id )
            after = fp;
    }

    BOOST_REQUIRE( after );
    const PCB_FIELD* value = after->GetField( FIELD_T::VALUE );

    BOOST_CHECK_EQUAL( value->GetText(), wxString( wxS( "10k1" ) ) );
    BOOST_CHECK_EQUAL( value->GetLayer(), layer );
    BOOST_CHECK( value->GetPosition() == position );
    BOOST_CHECK( value->GetTextSize() == size );
    BOOST_CHECK( value->IsVisible() );
}


// SketchRoute (token benchmark repro 8): routes at the net's net class width, also a class set
// after the router's rules were first built; an explicit track_width wins; a message with no
// board is a bad request, not unhandled.
BOOST_AUTO_TEST_CASE( SketchRouteWidthsAndBadRequest )
{
    BOARD* board = loadBoard( wxS( "issue25265" ) );

    std::vector<PAD*> pads;
    wxString          netName;

    for( FOOTPRINT* fp : board->Footprints() )
    {
        for( PAD* pad : fp->Pads() )
        {
            if( pad->GetNetname().Contains( wxS( "V+" ) ) )
            {
                pads.push_back( pad );
                netName = pad->GetNetname();
            }
        }
    }

    BOOST_REQUIRE_EQUAL( pads.size(), 2 );

    API_HANDLER_PCB handler( m_context );

    auto route = [&]( std::optional<int> aWidth, kiapi::backplane::SketchRouteResponse* aOut ) -> API_RESULT
                 {
                     kiapi::backplane::SketchRoute command;
                     *command.mutable_board() = makeBoardDocument( *board );

                     for( PAD* pad : pads )
                         command.add_items()->set_value( pad->m_Uuid.AsStdString() );

                     if( aWidth )
                         command.mutable_track_width()->set_value_nm( *aWidth );

                     kiapi::common::ApiRequest request;
                     request.mutable_header()->set_client_name( "kicad.qa" );
                     request.mutable_message()->PackFrom( command );

                     API_RESULT result = handler.Handle( request );

                     if( result.has_value() && aOut )
                         result->message().UnpackTo( aOut );

                     return result;
                 };

    auto newTrackWidths = [&]( const kiapi::backplane::SketchRouteResponse& aResponse )
                          {
                              std::set<int> widths;

                              for( const kiapi::common::types::KIID& id : aResponse.created_items() )
                              {
                                  for( PCB_TRACK* track : board->Tracks() )
                                  {
                                      if( track->m_Uuid.AsStdString() == id.value() && track->Type() == PCB_TRACE_T )
                                          widths.insert( track->GetWidth() );
                                  }
                              }

                              return widths;
                          };

    auto removeTracks = [&]()
                        {
                            std::vector<PCB_TRACK*> tracks( board->Tracks().begin(), board->Tracks().end() );

                            for( PCB_TRACK* track : tracks )
                            {
                                board->Remove( track );
                                delete track;
                            }
                        };

    // First route: builds the router's rules
    kiapi::backplane::SketchRouteResponse response;
    API_RESULT result = route( std::nullopt, &response );
    BOOST_REQUIRE_MESSAGE( result.has_value(), "SketchRoute failed" );
    BOOST_CHECK_EQUAL( response.connections(), 1 );
    BOOST_CHECK_EQUAL( response.routed() + response.failures_size(), response.connections() );
    removeTracks();

    // A net class set afterwards is honoured
    BOARD_DESIGN_SETTINGS&    bds = board->GetDesignSettings();
    std::shared_ptr<NETCLASS> wide = std::make_shared<NETCLASS>( wxS( "Wide" ) );
    wide->SetTrackWidth( 500000 );
    bds.m_NetSettings->SetNetclass( wxS( "Wide" ), wide );
    bds.m_NetSettings->SetNetclassPatternAssignment( netName, wxS( "Wide" ) );
    bds.m_NetSettings->ClearAllCaches();

    response.Clear();
    result = route( std::nullopt, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.routed(), 1 );
    BOOST_CHECK( newTrackWidths( response ) == std::set<int>{ 500000 } );
    removeTracks();

    // An explicit width wins
    response.Clear();
    result = route( 300000, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.routed(), 1 );
    BOOST_CHECK( newTrackWidths( response ) == std::set<int>{ 300000 } );

    // No board: a bad request
    kiapi::backplane::SketchRoute noBoard;
    noBoard.add_items()->set_value( pads[0]->m_Uuid.AsStdString() );
    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    request.mutable_message()->PackFrom( noBoard );
    result = handler.Handle( request );
    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


// OptimizeTracks (BackplaneWorks/Backplane_KiCad#35): the router's Optimize Selected Tracks on
// explicit track ids or the selection, headless.  issue18839 is a two-layer board with nothing on
// it but an Edge.Cuts arc and a copper arc on Net1, around (100..105, 100..105) mm.
namespace
{

struct OPTIMIZE_TRACKS_BOARD
{
    BOARD* board;

    NETINFO_ITEM* net( const wxString& aName )
    {
        if( NETINFO_ITEM* existing = board->FindNet( aName ) )
            return existing;

        NETINFO_ITEM* added = new NETINFO_ITEM( board, aName );
        board->Add( added );
        return board->FindNet( aName );
    }

    /// A chain of tracks through \a aPointsMm on F.Cu
    std::vector<PCB_TRACK*> line( const wxString& aNet, const std::vector<VECTOR2D>& aPointsMm,
                                  bool aLocked = false )
    {
        std::vector<PCB_TRACK*> tracks;

        for( size_t ii = 1; ii < aPointsMm.size(); ++ii )
        {
            PCB_TRACK* track = new PCB_TRACK( board );
            track->SetStart( VECTOR2I( pcbIUScale.mmToIU( aPointsMm[ii - 1].x ),
                                       pcbIUScale.mmToIU( aPointsMm[ii - 1].y ) ) );
            track->SetEnd( VECTOR2I( pcbIUScale.mmToIU( aPointsMm[ii].x ),
                                     pcbIUScale.mmToIU( aPointsMm[ii].y ) ) );
            track->SetWidth( pcbIUScale.mmToIU( 0.25 ) );
            track->SetLayer( F_Cu );
            track->SetNet( net( aNet ) );
            track->SetLocked( aLocked );
            board->Add( track );
            tracks.push_back( track );
        }

        return tracks;
    }

    PCB_TRACK* byId( const std::string& aId ) const
    {
        for( PCB_TRACK* track : board->Tracks() )
        {
            if( track->m_Uuid.AsStdString() == aId )
                return track;
        }

        return nullptr;
    }

    bool onBoard( const PCB_TRACK* aTrack ) const
    {
        return std::find( board->Tracks().begin(), board->Tracks().end(), aTrack )
               != board->Tracks().end();
    }
};


API_RESULT optimizeTracks( API_HANDLER_PCB& aHandler, const BOARD& aBoard,
                           const std::vector<const BOARD_ITEM*>& aItems,
                           kiapi::backplane::OptimizeTracksResponse* aOut )
{
    kiapi::backplane::OptimizeTracks command;
    *command.mutable_board() = makeBoardDocument( aBoard );

    for( const BOARD_ITEM* item : aItems )
        command.add_items()->set_value( item->m_Uuid.AsStdString() );

    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    request.mutable_message()->PackFrom( command );

    API_RESULT result = aHandler.Handle( request );

    if( result.has_value() && aOut )
        result->message().UnpackTo( aOut );

    return result;
}

} // namespace


// Explicit ids, no selection: a detour is straightened; asking for two tracks of the same line
// counts it once; tracks not asked for are left alone; the result is one pushed commit whose new
// tracks are in the connectivity and whose old ones are gone.  (A line that is only colinear
// pieces is already optimal to the router: its shape doesn't change, so it is left as it is.)
BOOST_AUTO_TEST_CASE( OptimizeTracksExplicitIds )
{
    BOARD*                bareBoard = loadBoard( wxS( "issue18839" ) );
    OPTIMIZE_TRACKS_BOARD b{ bareBoard };

    // (120,120) -> (125,120) -> (125,125) -> (130,125) -> (130,120) -> (135,120): 25 mm for 15
    std::vector<PCB_TRACK*> sig = b.line( wxS( "SIG" ), { { 120, 120 }, { 125, 120 }, { 125, 125 },
                                                          { 130, 125 }, { 130, 120 }, { 135, 120 } } );
    std::vector<PCB_TRACK*> other = b.line( wxS( "OTHER" ), { { 120, 140 }, { 125, 140 }, { 125, 145 },
                                                              { 130, 145 } } );
    const size_t trackCount = b.board->Tracks().size();
    const int    sigNet = sig[0]->GetNetCode();

    b.board->BuildConnectivity();

    API_HANDLER_PCB                          handler( m_context );
    kiapi::backplane::OptimizeTracksResponse response;
    API_RESULT result = optimizeTracks( handler, *b.board, { sig[1], sig[3] }, &response );

    BOOST_REQUIRE_MESSAGE( result.has_value(), "OptimizeTracks failed: "
                                                       << ( result.has_value() ? ""
                                                                : result.error().error_message() ) );
    BOOST_CHECK_EQUAL( response.considered(), 1 );
    BOOST_CHECK_EQUAL( response.optimized(), 1 );
    BOOST_CHECK_EQUAL( response.skipped(), 0 );
    BOOST_CHECK_EQUAL( response.removed_size(), (int) sig.size() );
    BOOST_REQUIRE_GE( response.changed_size(), 1 );

    // The old line is gone
    for( PCB_TRACK* old : sig )
        BOOST_CHECK( !b.onBoard( old ) );

    // The new one keeps the net, layer, width and both ends, and is shorter
    const VECTOR2I a( pcbIUScale.mmToIU( 120 ), pcbIUScale.mmToIU( 120 ) );
    const VECTOR2I z( pcbIUScale.mmToIU( 135 ), pcbIUScale.mmToIU( 120 ) );
    std::vector<BOARD_CONNECTED_ITEM*> changed;
    int                                endsAtA = 0;
    int                                endsAtZ = 0;
    double                             length = 0;

    for( const kiapi::common::types::KIID& id : response.changed() )
    {
        PCB_TRACK* track = b.byId( id.value() );
        BOOST_REQUIRE( track );
        BOOST_CHECK_EQUAL( track->GetNetCode(), sigNet );
        BOOST_CHECK_EQUAL( track->GetLayer(), F_Cu );
        BOOST_CHECK_EQUAL( track->GetWidth(), pcbIUScale.mmToIU( 0.25 ) );
        changed.push_back( track );
        length += track->GetLength();
        endsAtA += ( track->GetStart() == a ) + ( track->GetEnd() == a );
        endsAtZ += ( track->GetStart() == z ) + ( track->GetEnd() == z );
    }

    BOOST_CHECK_EQUAL( endsAtA, 1 );
    BOOST_CHECK_EQUAL( endsAtZ, 1 );
    BOOST_CHECK_LT( length, pcbIUScale.mmToIU( 25 ) );

    // Not asked for, not touched
    for( PCB_TRACK* track : other )
        BOOST_CHECK( b.onBoard( track ) );

    BOOST_CHECK_EQUAL( b.board->Tracks().size(), trackCount - sig.size() + changed.size() );

    // The commit was pushed: connectivity knows the new tracks and not the old ones
    std::vector<BOARD_CONNECTED_ITEM*> netItems =
            b.board->GetConnectivity()->GetNetItems( sigNet, { PCB_TRACE_T } );
    std::sort( netItems.begin(), netItems.end() );
    std::sort( changed.begin(), changed.end() );
    BOOST_CHECK( netItems == changed );

    // Optimal now: considered again, nothing to do, and no commit left open behind it
    response.Clear();
    result = optimizeTracks( handler, *b.board, { changed[0] }, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.considered(), 1 );
    BOOST_CHECK_EQUAL( response.optimized(), 0 );
    BOOST_CHECK_EQUAL( response.changed_size(), 0 );
    BOOST_CHECK( b.onBoard( static_cast<PCB_TRACK*>( changed[0] ) ) );

    kiapi::common::ApiRequest begin = makeBeginCommitRequest();
    BOOST_CHECK( handler.Handle( begin ).has_value() );

    // An id not on the board, or no board: bad requests
    kiapi::backplane::OptimizeTracks unknown;
    *unknown.mutable_board() = makeBoardDocument( *b.board );
    unknown.add_items()->set_value( "deadbeef-0000-0000-0000-000000000000" );
    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa.other" );
    request.mutable_message()->PackFrom( unknown );
    result = handler.Handle( request );
    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );

    kiapi::backplane::OptimizeTracks noBoard;
    noBoard.add_items()->set_value( changed[0]->m_Uuid.AsStdString() );
    request.mutable_message()->PackFrom( noBoard );
    result = handler.Handle( request );
    BOOST_REQUIRE( !result.has_value() );
    BOOST_CHECK_EQUAL( result.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
}


// No ids: the selection (kept on the items in a headless server) is used; nothing selected is
// nothing to do.
BOOST_AUTO_TEST_CASE( OptimizeTracksSelectionFallback )
{
    BOARD*                bareBoard = loadBoard( wxS( "issue18839" ) );
    OPTIMIZE_TRACKS_BOARD b{ bareBoard };

    // A detour: (120,120) -> (125,120) -> (125,125) -> (130,125) -> (130,120) -> (135,120)
    std::vector<PCB_TRACK*> sig = b.line( wxS( "SIG" ), { { 120, 120 }, { 125, 120 }, { 125, 125 },
                                                          { 130, 125 }, { 130, 120 }, { 135, 120 } } );
    std::vector<PCB_TRACK*> other = b.line( wxS( "OTHER" ), { { 120, 140 }, { 125, 140 },
                                                              { 130, 140 } } );

    API_HANDLER_PCB                          handler( m_context );
    kiapi::backplane::OptimizeTracksResponse response;

    // Nothing selected
    API_RESULT result = optimizeTracks( handler, *b.board, {}, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.considered(), 0 );
    BOOST_CHECK_EQUAL( response.optimized(), 0 );

    for( PCB_TRACK* track : sig )
        BOOST_CHECK( b.onBoard( track ) );

    // One track of the detour selected
    sig[2]->SetSelected();

    response.Clear();
    result = optimizeTracks( handler, *b.board, {}, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.considered(), 1 );
    BOOST_CHECK_EQUAL( response.optimized(), 1 );
    BOOST_CHECK_EQUAL( response.skipped(), 0 );
    BOOST_CHECK_EQUAL( response.removed_size(), (int) sig.size() );
    BOOST_REQUIRE_GE( response.changed_size(), 1 );

    // The detour is gone: the new line is shorter than the old one (25 mm)
    double length = 0;

    for( const kiapi::common::types::KIID& id : response.changed() )
    {
        PCB_TRACK* track = b.byId( id.value() );
        BOOST_REQUIRE( track );
        length += track->GetLength();
    }

    BOOST_CHECK_LT( length, pcbIUScale.mmToIU( 25 ) );
    BOOST_CHECK_GE( length, pcbIUScale.mmToIU( 15 ) - 1 );

    // The unselected line is untouched
    for( PCB_TRACK* track : other )
        BOOST_CHECK( b.onBoard( track ) );
}


// Differential pair members, lines with arcs and locked lines are counted and skipped, and
// nothing on the board changes.
BOOST_AUTO_TEST_CASE( OptimizeTracksSkipsDiffPairsArcsAndLocked )
{
    BOARD*                bareBoard = loadBoard( wxS( "issue18839" ) );
    OPTIMIZE_TRACKS_BOARD b{ bareBoard };

    PCB_TRACK* arc = nullptr;

    for( PCB_TRACK* track : b.board->Tracks() )
    {
        if( track->Type() == PCB_ARC_T )
            arc = track;
    }

    BOOST_REQUIRE( arc );

    std::vector<PCB_TRACK*> usbP = b.line( wxS( "USB_P" ), { { 120, 120 }, { 125, 120 }, { 130, 120 } } );
    std::vector<PCB_TRACK*> usbN = b.line( wxS( "USB_N" ), { { 120, 121 }, { 125, 121 }, { 130, 121 } } );
    std::vector<PCB_TRACK*> locked = b.line( wxS( "LOCKED" ), { { 120, 130 }, { 125, 130 }, { 130, 130 } },
                                             true );

    std::vector<PCB_TRACK*> before( b.board->Tracks().begin(), b.board->Tracks().end() );

    API_HANDLER_PCB                          handler( m_context );
    kiapi::backplane::OptimizeTracksResponse response;
    API_RESULT result = optimizeTracks( handler, *b.board,
                                        { usbP[0], usbP[1], usbN[1], arc, locked[0] }, &response );

    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.considered(), 4 );
    BOOST_CHECK_EQUAL( response.optimized(), 0 );
    BOOST_CHECK_EQUAL( response.skipped(), 4 );
    BOOST_CHECK_EQUAL( response.skipped_diff_pair(), 2 );
    BOOST_CHECK_EQUAL( response.skipped_arcs(), 1 );
    BOOST_CHECK_EQUAL( response.skipped_locked(), 1 );
    BOOST_CHECK_EQUAL( response.changed_size(), 0 );
    BOOST_CHECK_EQUAL( response.removed_size(), 0 );

    std::vector<PCB_TRACK*> after( b.board->Tracks().begin(), b.board->Tracks().end() );
    BOOST_CHECK( before == after );

    // Nothing was staged, so no commit was left open
    kiapi::common::ApiRequest begin = makeBeginCommitRequest();
    BOOST_CHECK( handler.Handle( begin ).has_value() );
}


// Inside a client's open commit the changes join it, unapplied until it ends, and dropping it
// puts the board back as it was: the whole optimization is one undoable step.
BOOST_AUTO_TEST_CASE( OptimizeTracksJoinsOpenCommit )
{
    BOARD*                bareBoard = loadBoard( wxS( "issue18839" ) );
    OPTIMIZE_TRACKS_BOARD b{ bareBoard };

    std::vector<PCB_TRACK*> sig = b.line( wxS( "SIG" ), { { 120, 120 }, { 125, 120 }, { 125, 125 },
                                                          { 130, 125 }, { 130, 120 }, { 135, 120 } } );
    std::vector<PCB_TRACK*> sig2 = b.line( wxS( "SIG2" ), { { 120, 135 }, { 123, 135 }, { 123, 139 },
                                                            { 127, 139 }, { 127, 135 }, { 130, 135 } } );
    std::vector<PCB_TRACK*> before( b.board->Tracks().begin(), b.board->Tracks().end() );

    b.board->BuildConnectivity();
    const unsigned unconnected = b.board->GetConnectivity()->GetUnconnectedCount( false );

    API_HANDLER_PCB handler( m_context );
    kiapi::common::ApiRequest begin = makeBeginCommitRequest();
    BOOST_REQUIRE( handler.Handle( begin ).has_value() );

    kiapi::backplane::OptimizeTracksResponse response;
    API_RESULT result = optimizeTracks( handler, *b.board, { sig[0], sig2[0] }, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.considered(), 2 );
    BOOST_CHECK_EQUAL( response.optimized(), 2 );
    BOOST_CHECK_GE( response.changed_size(), 2 );
    BOOST_CHECK_EQUAL( response.removed_size(), (int) ( sig.size() + sig2.size() ) );

    // Staged, not applied, while the client's commit is open
    std::vector<PCB_TRACK*> staged( b.board->Tracks().begin(), b.board->Tracks().end() );
    BOOST_CHECK( staged == before );

    kiapi::common::commands::EndCommit end;
    end.set_action( kiapi::common::commands::CMA_DROP );
    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    request.mutable_message()->PackFrom( end );
    BOOST_REQUIRE( handler.Handle( request ).has_value() );

    std::vector<PCB_TRACK*> after( b.board->Tracks().begin(), b.board->Tracks().end() );
    BOOST_CHECK( after == before );
    BOOST_CHECK_EQUAL( b.board->GetConnectivity()->GetUnconnectedCount( false ), unconnected );

    // And committed for real, both lines change in the one push
    response.Clear();
    result = optimizeTracks( handler, *b.board, { sig[0], sig2[0] }, &response );
    BOOST_REQUIRE( result.has_value() );
    BOOST_CHECK_EQUAL( response.optimized(), 2 );
    BOOST_CHECK_EQUAL( response.removed_size(), (int) ( sig.size() + sig2.size() ) );
    BOOST_CHECK_EQUAL( b.board->Tracks().size(),
                       before.size() - response.removed_size() + response.changed_size() );

    for( PCB_TRACK* old : sig )
        BOOST_CHECK( !b.onBoard( old ) );
    BOOST_CHECK_EQUAL( b.board->GetConnectivity()->GetUnconnectedCount( false ), unconnected );
}


BOOST_AUTO_TEST_SUITE_END()
