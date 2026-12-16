/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

#include <qa_utils/file_utils.h>
#include <qa_utils/wx_utils/unit_test_utils.h>
#include <boost/test/unit_test.hpp>

#include <pcbnew_utils/board_file_utils.h>
#include <pcbnew_utils/board_test_utils.h>

#include <board.h>
#include <footprint.h>
#include <gestfich.h>
#include <nlohmann/json.hpp>
#include <reporter.h>
#include <settings/settings_manager.h>
#include <exporters/step/exporter_step.h>


namespace
{

FOOTPRINT* cloneFootprint( BOARD& aBoard, const FOOTPRINT& aTemplate, const wxString& aRef,
                           const VECTOR2I& aOffset )
{
    FOOTPRINT* fp = static_cast<FOOTPRINT*>( aTemplate.Clone() );
    fp->SetReference( aRef );
    fp->Move( aOffset );
    fp->SetDNP( false );
    fp->Models().clear();
    aBoard.Add( fp );
    return fp;
}

} // namespace


BOOST_AUTO_TEST_SUITE( StepExportModelReport )


BOOST_AUTO_TEST_CASE( AllSevenStatusesReportedInJson )
{
    KI_TEST::SCOPED_TEMP_DIR workDir( wxS( "step_model_report_all" ) );

    const std::filesystem::path dataDir = std::filesystem::path( KI_TEST::GetPcbnewTestDataDir() );
    const std::filesystem::path validStep = dataDir / "step_model_colors" / "TO-252-2.step";
    const std::filesystem::path wrlSrc = dataDir / "step_embedded_alternates" / "R_1206_3216Metric.wrl";
    const std::filesystem::path stepGzSrc =
            dataDir / "step_embedded_alternates" / "R_1206_3216Metric.step.gz";

    std::filesystem::copy_file( wrlSrc, workDir.Path() / "R_1206_3216Metric.wrl" );
    std::filesystem::copy_file( stepGzSrc, workDir.Path() / "R_1206_3216Metric.step.gz" );

    const std::filesystem::path corruptStep = workDir.Path() / "corrupt.step";
    {
        std::ofstream bad( corruptStep, std::ios::binary );
        bad << "ISO-10303-21;\nCORRUPT_TRUNCATED_DATA\n";
    }

    SETTINGS_MANAGER       settingsManager;
    std::unique_ptr<BOARD> board;

    KI_TEST::LoadBoard( settingsManager, "issue16566", board );
    BOOST_REQUIRE( board );
    BOOST_REQUIRE_EQUAL( board->Footprints().size(), 1 );

    FOOTPRINT* u1 = board->Footprints().front();
    u1->SetReference( wxS( "U1" ) );
    u1->Models().clear();
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( validStep );
        m.m_Show = true;
        u1->Models().push_back( m );
    }

    // R1: VRML substituted with .step.gz
    FOOTPRINT* r1 = cloneFootprint( *board, *u1, wxS( "R1" ), VECTOR2I( 5000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( workDir.Path() / "R_1206_3216Metric.wrl" );
        m.m_Show = true;
        r1->Models().push_back( m );
    }

    // TP1: no 3D models at all
    cloneFootprint( *board, *u1, wxS( "TP1" ), VECTOR2I( 10000000, 0 ) );

    // J1: unresolved path
    FOOTPRINT* j1 = cloneFootprint( *board, *u1, wxS( "J1" ), VECTOR2I( 15000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( workDir.Path() / "does_not_exist.step" );
        m.m_Show = true;
        j1->Models().push_back( m );
    }

    // D1: corrupt STEP file -> load_failed
    FOOTPRINT* d1 = cloneFootprint( *board, *u1, wxS( "D1" ), VECTOR2I( 20000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( corruptStep );
        m.m_Show = true;
        d1->Models().push_back( m );
    }

    // U2: hidden model (m_Show = false)
    FOOTPRINT* u2 = cloneFootprint( *board, *u1, wxS( "U2" ), VECTOR2I( 25000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( validStep );
        m.m_Show = false;
        u2->Models().push_back( m );
    }

    // C1: DNP footprint with m_IncludeDNP = false -> filtered_dnp
    FOOTPRINT* c1 = cloneFootprint( *board, *u1, wxS( "C1" ), VECTOR2I( 30000000, 0 ) );
    c1->SetDNP( true );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( validStep );
        m.m_Show = true;
        c1->Models().push_back( m );
    }

    const std::filesystem::path outputStep = workDir.Path() / "board.step";
    const std::filesystem::path reportPath = workDir.Path() / "sub" / "model_report.json";

    EXPORTER_STEP_PARAMS params;
    params.m_SubstModels = true;
    params.m_IncludeDNP = false;
    params.m_ModelReportFile = FromFsPath( reportPath );

    WX_STRING_REPORTER reporter;
    EXPORTER_STEP      exporter( board.get(), params, &reporter );
    exporter.m_outputFile = FromFsPath( outputStep );

    // D1 has a corrupt STEP file which logs an OCCT error, so Export() returns false,
    // but the report file must still be written with every status accurately classified.
    BOOST_CHECK( !exporter.Export() );
    BOOST_REQUIRE( std::filesystem::exists( reportPath ) );

    std::ifstream  in( reportPath );
    nlohmann::json report;
    in >> report;

    BOOST_CHECK_EQUAL( report["schema_version"].get<int>(), 1 );
    BOOST_CHECK_EQUAL( report["summary"]["total_footprints"].get<size_t>(), 7U );
    BOOST_CHECK_EQUAL( report["summary"]["included"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["substituted"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["no_model"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["unresolved_path"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["load_failed"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["hidden"].get<size_t>(), 1U );
    BOOST_CHECK_EQUAL( report["summary"]["filtered_dnp"].get<size_t>(), 1U );

    std::map<std::string, nlohmann::json> byRef;

    for( const auto& entry : report["models"] )
        byRef[entry["ref"].get<std::string>()] = entry;

    BOOST_REQUIRE_EQUAL( byRef.size(), 7U );
    BOOST_CHECK_EQUAL( byRef["U1"]["status"].get<std::string>(), "included" );
    BOOST_CHECK_EQUAL( byRef["U1"]["model_index"].get<int>(), 0 );
    BOOST_CHECK_EQUAL( byRef["U1"]["uuid"].get<std::string>(), u1->m_Uuid.AsString().utf8_string() );

    BOOST_CHECK_EQUAL( byRef["R1"]["status"].get<std::string>(), "substituted" );
    BOOST_CHECK_EQUAL( byRef["R1"]["model_index"].get<int>(), 0 );

    BOOST_CHECK_EQUAL( byRef["TP1"]["status"].get<std::string>(), "no_model" );
    BOOST_CHECK_EQUAL( byRef["TP1"]["model_index"].get<int>(), -1 );

    BOOST_CHECK_EQUAL( byRef["J1"]["status"].get<std::string>(), "unresolved_path" );
    BOOST_CHECK_EQUAL( byRef["J1"]["model_index"].get<int>(), 0 );

    BOOST_CHECK_EQUAL( byRef["D1"]["status"].get<std::string>(), "load_failed" );
    BOOST_CHECK_EQUAL( byRef["D1"]["model_index"].get<int>(), 0 );

    BOOST_CHECK_EQUAL( byRef["U2"]["status"].get<std::string>(), "hidden" );
    BOOST_CHECK_EQUAL( byRef["U2"]["model_index"].get<int>(), 0 );

    BOOST_CHECK_EQUAL( byRef["C1"]["status"].get<std::string>(), "filtered_dnp" );
    BOOST_CHECK_EQUAL( byRef["C1"]["model_index"].get<int>(), -1 );
}


BOOST_AUTO_TEST_CASE( RequireRefsPassesAndFailsSelectively )
{
    KI_TEST::SCOPED_TEMP_DIR workDir( wxS( "step_model_report_require" ) );

    const std::filesystem::path dataDir = std::filesystem::path( KI_TEST::GetPcbnewTestDataDir() );
    const std::filesystem::path validStep = dataDir / "step_model_colors" / "TO-252-2.step";
    const std::filesystem::path wrlSrc = dataDir / "step_embedded_alternates" / "R_1206_3216Metric.wrl";
    const std::filesystem::path stepGzSrc =
            dataDir / "step_embedded_alternates" / "R_1206_3216Metric.step.gz";

    std::filesystem::copy_file( wrlSrc, workDir.Path() / "R_1206_3216Metric.wrl" );
    std::filesystem::copy_file( stepGzSrc, workDir.Path() / "R_1206_3216Metric.step.gz" );

    SETTINGS_MANAGER       settingsManager;
    std::unique_ptr<BOARD> board;

    KI_TEST::LoadBoard( settingsManager, "issue16566", board );
    BOOST_REQUIRE( board );

    FOOTPRINT* u1 = board->Footprints().front();
    u1->SetReference( wxS( "U1" ) );
    u1->Models().clear();
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( validStep );
        m.m_Show = true;
        u1->Models().push_back( m );
    }

    FOOTPRINT* r1 = cloneFootprint( *board, *u1, wxS( "R1" ), VECTOR2I( 5000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( workDir.Path() / "R_1206_3216Metric.wrl" );
        m.m_Show = true;
        r1->Models().push_back( m );
    }

    // TP1 has no model; J1 has an unresolved path (both are non-required in the passing case).
    cloneFootprint( *board, *u1, wxS( "TP1" ), VECTOR2I( 10000000, 0 ) );
    FOOTPRINT* j1 = cloneFootprint( *board, *u1, wxS( "J1" ), VECTOR2I( 15000000, 0 ) );
    {
        FP_3DMODEL m;
        m.m_Filename = FromFsPath( workDir.Path() / "missing_j1.step" );
        m.m_Show = true;
        j1->Models().push_back( m );
    }

    // 1. Passing case: required refs U1, R1 are included/substituted; TP1/J1 missing is allowed.
    {
        const std::filesystem::path reportPath = workDir.Path() / "pass_report.json";
        EXPORTER_STEP_PARAMS        params;
        params.m_SubstModels = true;
        params.m_ModelReportFile = FromFsPath( reportPath );
        params.m_RequireRefs = wxS( "U1, R1, U*" );

        WX_STRING_REPORTER reporter;
        EXPORTER_STEP      exporter( board.get(), params, &reporter );
        exporter.m_outputFile = FromFsPath( workDir.Path() / "pass.step" );

        BOOST_CHECK( exporter.Export() );
        BOOST_CHECK( exporter.GetMissingRequiredRefs().empty() );
        BOOST_REQUIRE( std::filesystem::exists( reportPath ) );

        std::ifstream  in( reportPath );
        nlohmann::json report;
        in >> report;
        BOOST_CHECK( report["missing_required_refs"].empty() );
    }

    // 2. Failing case: J1 (unresolved_path), TP1 (no_model), and U99 (absent) are required.
    {
        const std::filesystem::path reportPath = workDir.Path() / "fail_report.json";
        EXPORTER_STEP_PARAMS        params;
        params.m_SubstModels = true;
        params.m_ModelReportFile = FromFsPath( reportPath );
        params.m_RequireRefs = wxS( "U1, J*, TP1, U99" );

        WX_STRING_REPORTER reporter;
        EXPORTER_STEP      exporter( board.get(), params, &reporter );
        exporter.m_outputFile = FromFsPath( workDir.Path() / "fail.step" );

        BOOST_CHECK( !exporter.Export() );
        BOOST_CHECK( reporter.HasMessageOfSeverity( RPT_SEVERITY_ERROR ) );
        BOOST_REQUIRE( std::filesystem::exists( reportPath ) );

        std::ifstream  in( reportPath );
        nlohmann::json report;
        in >> report;

        const std::vector<std::string> missing =
                report["missing_required_refs"].get<std::vector<std::string>>();
        BOOST_REQUIRE_EQUAL( missing.size(), 3U );
        BOOST_CHECK_EQUAL( missing[0], "J1" );
        BOOST_CHECK_EQUAL( missing[1], "TP1" );
        BOOST_CHECK_EQUAL( missing[2], "U99" );
    }
}


BOOST_AUTO_TEST_SUITE_END()
