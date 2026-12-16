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

#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>

#include <boost/test/unit_test.hpp>

#include <wx/dir.h>
#include <wx/filename.h>

#include <qa_utils/file_utils.h>
#include <qa_utils/wx_utils/unit_test_utils.h>

#include <api/api_handler_libraries.h>
#include <api/api_handler_pcb.h>
#include <api/headless_pcb_context.h>

#include <api/backplane/footprint_library.pb.h>
#include <api/common/commands/library_commands.pb.h>
#include <api/common/envelope.pb.h>
#include <api/common/types/base_types.pb.h>
#include <api/common/types/library_types.pb.h>

#include <board.h>
#include <footprint.h>
#include <footprint_library_adapter.h>
#include <libraries/library_manager.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_field.h>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <pcb_shape.h>
#include <pgm_base.h>
#include <project_pcb.h>
#include <settings/settings_manager.h>


namespace
{

template <typename HandlerT, typename ReqT>
API_RESULT sendRequest( HandlerT& aHandler, const ReqT& aCommand )
{
    kiapi::common::ApiRequest request;
    request.mutable_header()->set_client_name( "kicad.qa" );
    BOOST_REQUIRE( request.mutable_message()->PackFrom( aCommand ) );
    return aHandler.Handle( request );
}


std::string readFileText( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath, std::ios::binary );
    BOOST_REQUIRE_MESSAGE( in.is_open(), "could not open " << aPath );
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}


struct API_FOOTPRINT_LIBRARY_FIXTURE
{
    std::optional<KI_TEST::SCOPED_TEMP_PROJECT> m_tempProject;
    std::shared_ptr<HEADLESS_PCB_CONTEXT> m_context;
    BOARD*                                m_board = nullptr;

    API_FOOTPRINT_LIBRARY_FIXTURE() :
            m_tempProject( std::in_place, Pgm().GetSettingsManager(), wxS( "api_fplib_" ), wxS( "test" ) )
    {
        Pgm().GetLibraryManager().ProjectChanged();

        std::unique_ptr<BOARD> board = std::make_unique<BOARD>();
        wxFileName             boardFn( m_tempProject->DirStr(), wxS( "test.kicad_pcb" ) );
        board->SetFileName( boardFn.GetFullPath() );

        m_board = board.get();
        m_context = std::make_shared<HEADLESS_PCB_CONTEXT>( std::move( board ), &m_tempProject->Project(), nullptr );
    }

    ~API_FOOTPRINT_LIBRARY_FIXTURE()
    {
        m_context.reset();
        // Switching active projects unloads the old project. Release its owner first.
        m_tempProject.reset();
        Pgm().GetSettingsManager().LoadProject( wxEmptyString );
        Pgm().GetLibraryManager().ProjectChanged();
    }

    kiapi::common::types::DocumentSpecifier boardDoc() const
    {
        kiapi::common::types::DocumentSpecifier doc;
        doc.set_type( kiapi::common::types::DocumentType::DOCTYPE_PCB );
        doc.set_board_filename( "test.kicad_pcb" );
        return doc;
    }

    /// Creates a realistic placed footprint on the board with board-instance state:
    /// non-zero board coords, 90 deg rotation, flipped to B.Cu, connected nets,
    /// silkscreen graphic, 3D model, sheet path/name/file, locked/placed flags.
    FOOTPRINT* addPlacedFootprint()
    {
        NETINFO_ITEM* netVdd = new NETINFO_ITEM( m_board, wxS( "VDD_3V3" ), 1 );
        NETINFO_ITEM* netGnd = new NETINFO_ITEM( m_board, wxS( "GND" ), 2 );
        m_board->Add( netVdd );
        m_board->Add( netGnd );

        FOOTPRINT* fp = new FOOTPRINT( m_board );
        fp->SetFPID( LIB_ID( wxS( "OldLib" ), wxS( "OldFootprint" ) ) );
        fp->SetReference( wxS( "J1" ) );
        fp->SetValue( wxS( "TL6_BoardValue" ) );
        fp->SetLibDescription( wxS( "6-pin twist-lock target" ) );
        fp->SetKeywords( wxS( "pogo twistlock" ) );
        fp->SetPosition( VECTOR2I( 0, 0 ) );

        if( PCB_FIELD* fpField = fp->GetField( FIELD_T::FOOTPRINT ) )
            fpField->SetText( wxS( "OldLib:OldFootprint" ) );

        PAD* pad1 = new PAD( fp );
        pad1->SetNumber( wxS( "1" ) );
        pad1->SetAttribute( PAD_ATTRIB::SMD );
        pad1->SetLayerSet( PAD::SMDMask() );
        pad1->SetShape( F_Cu, PAD_SHAPE::CIRCLE );
        pad1->SetSize( F_Cu, VECTOR2I( pcbIUScale.mmToIU( 1.2 ), pcbIUScale.mmToIU( 1.2 ) ) );
        pad1->SetPosition( VECTOR2I( pcbIUScale.mmToIU( -2.0 ), 0 ) );
        pad1->SetNet( netVdd );
        fp->Add( pad1 );

        PAD* pad2 = new PAD( fp );
        pad2->SetNumber( wxS( "2" ) );
        pad2->SetAttribute( PAD_ATTRIB::SMD );
        pad2->SetLayerSet( PAD::SMDMask() );
        pad2->SetShape( F_Cu, PAD_SHAPE::CIRCLE );
        pad2->SetSize( F_Cu, VECTOR2I( pcbIUScale.mmToIU( 1.2 ), pcbIUScale.mmToIU( 1.2 ) ) );
        pad2->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 2.0 ), 0 ) );
        pad2->SetNet( netGnd );
        fp->Add( pad2 );

        PCB_SHAPE* silk = new PCB_SHAPE( fp );
        silk->SetShape( SHAPE_T::RECTANGLE );
        silk->SetLayer( F_SilkS );
        silk->SetStroke( STROKE_PARAMS( pcbIUScale.mmToIU( 0.12 ), LINE_STYLE::SOLID ) );
        silk->SetStart( VECTOR2I( pcbIUScale.mmToIU( -3.0 ), pcbIUScale.mmToIU( -1.5 ) ) );
        silk->SetEnd( VECTOR2I( pcbIUScale.mmToIU( 3.0 ), pcbIUScale.mmToIU( 1.5 ) ) );
        fp->Add( silk );

        FP_3DMODEL model;
        model.m_Filename = wxS( "${KIPRJMOD}/models/TL6_Target.step" );
        model.m_Show = true;
        fp->Add3DModel( &model );

        // Apply board-instance state: move to board coords, rotate, flip to B.Cu, set sheet/flags.
        fp->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 123.4 ), pcbIUScale.mmToIU( 56.7 ) ) );
        fp->SetOrientation( EDA_ANGLE( 90.0, DEGREES_T ) );
        fp->Flip( fp->GetPosition(), FLIP_DIRECTION::LEFT_RIGHT );
        fp->SetLocked( true );
        fp->SetIsPlaced( true );
        fp->SetSheetname( wxS( "PowerStage" ) );
        fp->SetSheetfile( wxS( "power_stage.kicad_sch" ) );

        KIID_PATH path;
        path.push_back( KIID( "11111111-2222-3333-4444-555555555555" ) );
        fp->SetPath( path );

        m_board->Add( fp );
        return fp;
    }
};

} // namespace


BOOST_FIXTURE_TEST_SUITE( ApiFootprintLibrary, API_FOOTPRINT_LIBRARY_FIXTURE )


BOOST_AUTO_TEST_CASE( AddLibraryTableEntryCreatesPrettyAndPersists )
{
    API_HANDLER_LIBRARIES libHandler( LIBRARY_TABLE_TYPE::FOOTPRINT );

    // Reject LTS_BOTH cleanly.
    {
        kiapi::common::commands::AddLibraryTableEntry cmd;
        cmd.set_scope( kiapi::common::types::LibraryTableScope::LTS_BOTH );
        cmd.mutable_entry()->set_nickname( "BadScope" );
        cmd.mutable_entry()->set_uri( "${KIPRJMOD}/BadScope.pretty" );
        cmd.mutable_entry()->set_type( kiapi::common::types::LibraryType::LT_FOOTPRINT );

        API_RESULT res = sendRequest( libHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // Add a project footprint library with a bare relative URI; expect ${KIPRJMOD}/ normalization
    // and automatic .pretty directory creation on disk.
    {
        kiapi::common::commands::AddLibraryTableEntry cmd;
        cmd.set_scope( kiapi::common::types::LibraryTableScope::LTS_PROJECT );
        cmd.mutable_entry()->set_nickname( "TwistLock" );
        cmd.mutable_entry()->set_uri( "TwistLock.pretty" );
        cmd.mutable_entry()->set_type( kiapi::common::types::LibraryType::LT_FOOTPRINT );
        cmd.mutable_entry()->set_description( "Custom twist-lock footprints" );

        API_RESULT res = sendRequest( libHandler, cmd );
        BOOST_REQUIRE_MESSAGE( res.has_value(),
                               ( res.has_value() ? std::string() : res.error().error_message() ) );

        kiapi::common::types::LibraryCommandStatus status;
        BOOST_REQUIRE( res->message().UnpackTo( &status ) );
        BOOST_CHECK_EQUAL( status.code(), kiapi::common::types::LibraryCommandStatus::LCS_OK );
    }

    const std::filesystem::path projDir( m_tempProject->DirStr().ToStdString() );
    BOOST_CHECK( std::filesystem::is_directory( projDir / "TwistLock.pretty" ) );
    BOOST_CHECK( std::filesystem::is_regular_file( projDir / "fp-lib-table" ) );

    // Duplicate nickname must return LCS_ALREADY_EXISTS.
    {
        kiapi::common::commands::AddLibraryTableEntry cmd;
        cmd.set_scope( kiapi::common::types::LibraryTableScope::LTS_PROJECT );
        cmd.mutable_entry()->set_nickname( "TwistLock" );
        cmd.mutable_entry()->set_uri( "${KIPRJMOD}/TwistLock.pretty" );
        cmd.mutable_entry()->set_type( kiapi::common::types::LibraryType::LT_FOOTPRINT );

        API_RESULT res = sendRequest( libHandler, cmd );
        BOOST_REQUIRE( res.has_value() );

        kiapi::common::types::LibraryCommandStatus status;
        BOOST_REQUIRE( res->message().UnpackTo( &status ) );
        BOOST_CHECK_EQUAL( status.code(), kiapi::common::types::LibraryCommandStatus::LCS_ALREADY_EXISTS );
    }

    // Verify via GetLibraryTable (raw and substituted).
    {
        kiapi::common::commands::GetLibraryTable getCmd;
        getCmd.set_type( kiapi::common::types::LibraryType::LT_FOOTPRINT );
        getCmd.set_scope( kiapi::common::types::LibraryTableScope::LTS_PROJECT );
        getCmd.set_substituted( false );

        API_RESULT res = sendRequest( libHandler, getCmd );
        BOOST_REQUIRE( res.has_value() );

        kiapi::common::commands::LibraryTableResponse tableResp;
        BOOST_REQUIRE( res->message().UnpackTo( &tableResp ) );
        BOOST_CHECK( tableResp.table().valid() );
        BOOST_REQUIRE_EQUAL( tableResp.rows_size(), 1 );
        BOOST_CHECK_EQUAL( tableResp.rows( 0 ).nickname(), "TwistLock" );
        BOOST_CHECK_EQUAL( tableResp.rows( 0 ).uri(), "${KIPRJMOD}/TwistLock.pretty" );
        BOOST_CHECK_EQUAL( tableResp.rows( 0 ).description(), "Custom twist-lock footprints" );

        getCmd.set_substituted( true );
        API_RESULT subRes = sendRequest( libHandler, getCmd );
        BOOST_REQUIRE( subRes.has_value() );

        kiapi::common::commands::LibraryTableResponse subResp;
        BOOST_REQUIRE( subRes->message().UnpackTo( &subResp ) );
        BOOST_REQUIRE_EQUAL( subResp.rows_size(), 1 );
        BOOST_CHECK( subResp.rows( 0 ).uri().find( "${KIPRJMOD}" ) == std::string::npos );
        BOOST_CHECK( subResp.rows( 0 ).uri().find( "TwistLock.pretty" ) != std::string::npos );
    }
}


BOOST_AUTO_TEST_CASE( SaveFootprintToLibraryRoundTripAndStripping )
{
    API_HANDLER_LIBRARIES libHandler( LIBRARY_TABLE_TYPE::FOOTPRINT );
    API_HANDLER_PCB       pcbHandler( m_context );

    // 1. Register project footprint library via IPC AddLibraryTableEntry.
    {
        kiapi::common::commands::AddLibraryTableEntry addCmd;
        addCmd.set_scope( kiapi::common::types::LibraryTableScope::LTS_PROJECT );
        addCmd.mutable_entry()->set_nickname( "TwistLock" );
        addCmd.mutable_entry()->set_uri( "${KIPRJMOD}/TwistLock.pretty" );
        addCmd.mutable_entry()->set_type( kiapi::common::types::LibraryType::LT_FOOTPRINT );

        API_RESULT res = sendRequest( libHandler, addCmd );
        BOOST_REQUIRE( res.has_value() );

        kiapi::common::types::LibraryCommandStatus status;
        BOOST_REQUIRE( res->message().UnpackTo( &status ) );
        BOOST_REQUIRE_EQUAL( status.code(), kiapi::common::types::LibraryCommandStatus::LCS_OK );
    }

    // 2. Place a footprint with rich board-instance state on the board.
    FOOTPRINT* boardFp = addPlacedFootprint();
    const KIID boardFpId = boardFp->m_Uuid;

    // 3. Save to registered library nickname via IPC SaveFootprintToLibrary.
    kiapi::backplane::SaveFootprintToLibrary saveCmd;
    *saveCmd.mutable_board() = boardDoc();
    saveCmd.mutable_footprint_id()->set_value( boardFpId.AsString() );
    saveCmd.set_library( "TwistLock" );
    saveCmd.set_name( "TL6_Target" );
    saveCmd.set_overwrite( false );

    API_RESULT saveRes = sendRequest( pcbHandler, saveCmd );
    BOOST_REQUIRE_MESSAGE( saveRes.has_value(),
                           ( saveRes.has_value() ? std::string() : saveRes.error().error_message() ) );

    kiapi::backplane::SaveFootprintToLibraryResponse resp;
    BOOST_REQUIRE( saveRes->message().UnpackTo( &resp ) );
    BOOST_CHECK( resp.saved() );
    BOOST_CHECK( !resp.already_exists() );
    BOOST_CHECK_EQUAL( resp.lib_id().library_nickname(), "TwistLock" );
    BOOST_CHECK_EQUAL( resp.lib_id().entry_name(), "TL6_Target" );
    BOOST_CHECK( std::filesystem::is_regular_file( resp.file_path() ) );

    // 4. Verify raw .kicad_mod text stripped board-instance artifacts.
    const std::string rawMod = readFileText( resp.file_path() );
    BOOST_CHECK( rawMod.find( "(footprint \"TL6_Target\"" ) != std::string::npos );
    BOOST_CHECK( rawMod.find( "(layer \"F.Cu\")" ) != std::string::npos );
    BOOST_CHECK( rawMod.find( "\"REF**\"" ) != std::string::npos );
    BOOST_CHECK( rawMod.find( "(net " ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "VDD_3V3" ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "(sheetname " ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "(sheetfile " ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "(path " ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "\"J1\"" ) == std::string::npos );
    BOOST_CHECK( rawMod.find( "TL6_Target.step" ) != std::string::npos );

    // 5. Reload via FOOTPRINT_LIBRARY_ADAPTER and verify geometry, pads, graphics, 3D model, and clean state.
    FOOTPRINT_LIBRARY_ADAPTER* adapter = PROJECT_PCB::FootprintLibAdapter( &m_tempProject->Project() );
    BOOST_REQUIRE( adapter );

    std::unique_ptr<FOOTPRINT> loaded( adapter->LoadFootprint( wxS( "TwistLock" ), wxS( "TL6_Target" ), true ) );
    BOOST_REQUIRE( loaded );
    BOOST_CHECK_EQUAL( loaded->GetLayer(), F_Cu );
    BOOST_CHECK_EQUAL( loaded->GetPosition(), VECTOR2I( 0, 0 ) );
    BOOST_CHECK( loaded->GetOrientation().IsZero() );
    BOOST_CHECK_EQUAL( loaded->GetReference(), wxS( "REF**" ) );
    BOOST_CHECK_EQUAL( loaded->GetValue(), wxS( "TL6_Target" ) );
    BOOST_CHECK( !loaded->IsLocked() );
    BOOST_CHECK( !loaded->IsPlaced() );
    BOOST_CHECK( loaded->GetPath().empty() );
    BOOST_CHECK( loaded->GetSheetname().IsEmpty() );
    BOOST_CHECK( loaded->GetSheetfile().IsEmpty() );
    BOOST_CHECK_EQUAL( loaded->GetLibDescription(), wxS( "6-pin twist-lock target" ) );
    BOOST_CHECK_EQUAL( loaded->GetKeywords(), wxS( "pogo twistlock" ) );

    BOOST_REQUIRE_EQUAL( loaded->Pads().size(), 2u );

    for( const PAD* pad : loaded->Pads() )
    {
        BOOST_CHECK_EQUAL( pad->GetNetCode(), 0 );
        BOOST_CHECK( pad->GetNetname().IsEmpty() );
    }

    BOOST_CHECK_EQUAL( loaded->GraphicalItems().size(), 1u );
    BOOST_REQUIRE_EQUAL( loaded->Models().size(), 1u );
    BOOST_CHECK_EQUAL( loaded->Models().front().m_Filename, wxS( "${KIPRJMOD}/models/TL6_Target.step" ) );

    // 6. Verify source board footprint was NOT mutated (since relink_board_footprint was false).
    BOOST_CHECK_EQUAL( boardFp->GetReference(), wxS( "J1" ) );
    BOOST_CHECK_EQUAL( boardFp->GetLayer(), B_Cu );
    BOOST_CHECK_EQUAL( boardFp->GetFPID().GetUniStringLibNickname(), wxS( "OldLib" ) );
    BOOST_REQUIRE( boardFp->FindPadByNumber( wxS( "1" ) ) );
    BOOST_REQUIRE( boardFp->FindPadByNumber( wxS( "2" ) ) );
    BOOST_CHECK_EQUAL( boardFp->FindPadByNumber( wxS( "1" ) )->GetNetname(), wxS( "VDD_3V3" ) );
    BOOST_CHECK_EQUAL( boardFp->FindPadByNumber( wxS( "2" ) )->GetNetname(), wxS( "GND" ) );

    // 7. Re-saving with overwrite = false must report already_exists = true and saved = false.
    API_RESULT noOverwriteRes = sendRequest( pcbHandler, saveCmd );
    BOOST_REQUIRE( noOverwriteRes.has_value() );
    kiapi::backplane::SaveFootprintToLibraryResponse noOverwriteResp;
    BOOST_REQUIRE( noOverwriteRes->message().UnpackTo( &noOverwriteResp ) );
    BOOST_CHECK( !noOverwriteResp.saved() );
    BOOST_CHECK( noOverwriteResp.already_exists() );

    // 8. Re-saving with overwrite = true and relink_board_footprint = true must succeed and relink.
    saveCmd.set_overwrite( true );
    saveCmd.set_relink_board_footprint( true );
    API_RESULT overwriteRes = sendRequest( pcbHandler, saveCmd );
    BOOST_REQUIRE( overwriteRes.has_value() );
    kiapi::backplane::SaveFootprintToLibraryResponse overwriteResp;
    BOOST_REQUIRE( overwriteRes->message().UnpackTo( &overwriteResp ) );
    BOOST_CHECK( overwriteResp.saved() );
    BOOST_CHECK( !overwriteResp.already_exists() );
    BOOST_CHECK_EQUAL( boardFp->GetFPID().GetUniStringLibNickname(), wxS( "TwistLock" ) );
    BOOST_CHECK_EQUAL( boardFp->GetFPID().GetUniStringLibItemName(), wxS( "TL6_Target" ) );
}


BOOST_AUTO_TEST_CASE( SaveFootprintToLibraryByPathAndErrorCases )
{
    API_HANDLER_PCB pcbHandler( m_context );
    FOOTPRINT*      boardFp = addPlacedFootprint();

    // Direct unregistered .pretty path without create_library_if_missing must fail cleanly.
    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        *cmd.mutable_board() = boardDoc();
        cmd.mutable_footprint_id()->set_value( boardFp->m_Uuid.AsString() );
        cmd.set_library( "${KIPRJMOD}/DirectOut.pretty" );
        cmd.set_name( "DirectPart" );
        cmd.set_create_library_if_missing( false );

        API_RESULT res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    // With create_library_if_missing = true, creates the .pretty directory and writes the .kicad_mod.
    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        *cmd.mutable_board() = boardDoc();
        cmd.mutable_footprint_id()->set_value( boardFp->m_Uuid.AsString() );
        cmd.set_library( "${KIPRJMOD}/DirectOut.pretty" );
        cmd.set_name( "DirectPart" );
        cmd.set_create_library_if_missing( true );
        cmd.set_overwrite( true );

        API_RESULT res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE_MESSAGE( res.has_value(),
                               ( res.has_value() ? std::string() : res.error().error_message() ) );

        kiapi::backplane::SaveFootprintToLibraryResponse resp;
        BOOST_REQUIRE( res->message().UnpackTo( &resp ) );
        BOOST_CHECK( resp.saved() );
        BOOST_CHECK( resp.lib_id().library_nickname().empty() );
        BOOST_CHECK_EQUAL( resp.lib_id().entry_name(), "DirectPart" );
        BOOST_CHECK( std::filesystem::is_regular_file( resp.file_path() ) );

        // Parse back with PCB_IO_KICAD_SEXPR directly to verify valid .kicad_mod syntax.
        PCB_IO_KICAD_SEXPR         reader;
        const wxFileName           dirFn( wxString::FromUTF8( resp.file_path() ) );
        std::unique_ptr<FOOTPRINT> parsed( reader.FootprintLoad( dirFn.GetPath(), wxS( "DirectPart" ) ) );
        BOOST_REQUIRE( parsed );
        BOOST_CHECK_EQUAL( parsed->Pads().size(), 2u );
        BOOST_CHECK_EQUAL( parsed->GetLayer(), F_Cu );
    }

    // Error cases: missing board, nonexistent KIID, unknown nickname, invalid name.
    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        API_RESULT                               res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        *cmd.mutable_board() = boardDoc();
        cmd.mutable_footprint_id()->set_value( "00000000-0000-0000-0000-000000000001" );
        cmd.set_library( "${KIPRJMOD}/DirectOut.pretty" );
        cmd.set_name( "NoSuchFp" );

        API_RESULT res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        *cmd.mutable_board() = boardDoc();
        cmd.mutable_footprint_id()->set_value( boardFp->m_Uuid.AsString() );
        cmd.set_library( "NonexistentLibNickname" );
        cmd.set_name( "Part" );

        API_RESULT res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }

    {
        kiapi::backplane::SaveFootprintToLibrary cmd;
        *cmd.mutable_board() = boardDoc();
        cmd.mutable_footprint_id()->set_value( boardFp->m_Uuid.AsString() );
        cmd.set_library( "${KIPRJMOD}/DirectOut.pretty" );
        cmd.set_name( "../Escape" );

        API_RESULT res = sendRequest( pcbHandler, cmd );
        BOOST_REQUIRE( !res.has_value() );
        BOOST_CHECK_EQUAL( res.error().status(), kiapi::common::ApiStatusCode::AS_BAD_REQUEST );
    }
}


BOOST_AUTO_TEST_SUITE_END()
