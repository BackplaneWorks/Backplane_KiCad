/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <footprint.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.h>
#include <pcb_track.h>
#include <pcbnew_utils/board_test_utils.h>
#include <zone.h>

#include <openems/openems_board_extractor.h>
#include <openems/openems_csxcad_xml.h>
#include <openems/openems_fdtd_solver.h>
#include <openems/openems_gpu_backend.h>
#include <openems/openems_settings.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>

namespace
{

static int Mm( double aMm )
{
    return pcbIUScale.mmToIU( aMm );
}

/**
 * Create a canonical 2-layer 50-ohm microstrip PCB on FR4:
 * - Stackup: F.Cu (35 um) / FR4 Core (0.8 mm, er = 4.4, tanD = 0.02) / B.Cu (35 um)
 * - 50-ohm trace: width 1.50 mm, length 16.0 mm on F.Cu (net "RF_50")
 * - Solid B.Cu GND copper zone covering 24 x 12 mm
 * - Optional via and extra trace on a second net to test selection filtering
 */
static std::unique_ptr<BOARD> CreateCanonicalMicrostripBoard( PCB_TRACK** aMainTrackOut = nullptr )
{
    auto board = std::make_unique<BOARD>();
    board->SetFileName( "microstrip_50ohm_test.kicad_pcb" );

    BOARD_DESIGN_SETTINGS& ds = board->GetDesignSettings();
    ds.SetCopperLayerCount( 2 );
    ds.SetBoardThickness( Mm( 0.87 ) );

    BOARD_STACKUP& stackup = ds.GetStackupDescriptor();
    stackup.SynchronizeWithBoard( &ds );

    for( BOARD_STACKUP_ITEM* item : stackup.GetList() )
    {
        if( !item )
            continue;

        if( item->GetType() == BS_ITEM_TYPE_COPPER )
        {
            item->SetThickness( Mm( 0.035 ) );
        }
        else if( item->GetType() == BS_ITEM_TYPE_DIELECTRIC )
        {
            item->SetMaterial( "FR4" );
            item->SetThickness( Mm( 0.80 ) );
            item->SetEpsilonR( 4.4 );
            item->SetLossTangent( 0.02 );
        }
    }

    auto* netGnd = new NETINFO_ITEM( board.get(), "GND", 1 );
    auto* netRf  = new NETINFO_ITEM( board.get(), "RF_50", 2 );
    auto* netAux = new NETINFO_ITEM( board.get(), "AUX_SIG", 3 );
    board->Add( netGnd );
    board->Add( netRf );
    board->Add( netAux );

    // 50-ohm microstrip trace on F.Cu: (4, 6) -> (20, 6) mm, width 1.5 mm
    auto* track = new PCB_TRACK( board.get() );
    track->SetLayer( F_Cu );
    track->SetWidth( Mm( 1.5 ) );
    track->SetStart( VECTOR2I( Mm( 4.0 ), Mm( 6.0 ) ) );
    track->SetEnd( VECTOR2I( Mm( 20.0 ), Mm( 6.0 ) ) );
    track->SetNet( netRf );
    board->Add( track );

    if( aMainTrackOut )
        *aMainTrackOut = track;

    // Secondary trace on AUX_SIG to verify selection-only filtering
    auto* auxTrack = new PCB_TRACK( board.get() );
    auxTrack->SetLayer( F_Cu );
    auxTrack->SetWidth( Mm( 0.3 ) );
    auxTrack->SetStart( VECTOR2I( Mm( 4.0 ), Mm( 10.0 ) ) );
    auxTrack->SetEnd( VECTOR2I( Mm( 12.0 ), Mm( 10.0 ) ) );
    auxTrack->SetNet( netAux );
    board->Add( auxTrack );

    // Ground stitching via
    auto* via = new PCB_VIA( board.get() );
    via->SetPosition( VECTOR2I( Mm( 2.0 ), Mm( 2.0 ) ) );
    via->SetWidth( F_Cu, Mm( 0.6 ) );
    via->SetDrill( Mm( 0.3 ) );
    via->SetLayerPair( F_Cu, B_Cu );
    via->SetNet( netGnd );
    board->Add( via );

    // Solid GND zone on B.Cu covering (0, 0) -> (24, 12) mm
    auto* gndZone = new ZONE( board.get() );
    gndZone->SetLayer( B_Cu );
    gndZone->SetNet( netGnd );
    SHAPE_POLY_SET* outline = gndZone->Outline();
    outline->NewOutline();
    outline->Append( Mm( 0.0 ), Mm( 0.0 ) );
    outline->Append( Mm( 24.0 ), Mm( 0.0 ) );
    outline->Append( Mm( 24.0 ), Mm( 12.0 ) );
    outline->Append( Mm( 0.0 ), Mm( 12.0 ) );
    board->Add( gndZone );

    return board;
}

} // namespace


BOOST_AUTO_TEST_SUITE( OpenEmsIntegrationSuite )


BOOST_AUTO_TEST_CASE( StackupAndSelectedItemExtraction )
{
    PCB_TRACK* mainTrack = nullptr;
    auto       board     = CreateCanonicalMicrostripBoard( &mainTrack );
    BOOST_REQUIRE( mainTrack != nullptr );

    OPENEMS::GLOBAL_SETTINGS solver;
    solver.fStartGHz       = 0.5;
    solver.fStopGHz        = 8.0;
    solver.meshDensity     = static_cast<int>( OPENEMS::MESH_DENSITY::COARSE );
    solver.gradedMeshRatio = 1.4;

    // 1. Full board extraction
    OPENEMS::PROJECT_SETUP fullSetup;
    fullSetup.scope = OPENEMS::SIM_SCOPE::FULL_BOARD;

    OPENEMS::BOARD_EM_MODEL fullModel;
    std::string             err;
    BOOST_REQUIRE_MESSAGE( OPENEMS::ExtractBoardEmModel( board.get(), fullSetup, solver, {}, fullModel, &err ),
                           err );

    BOOST_CHECK_GE( fullModel.stackup.size(), 3u );
    BOOST_CHECK_EQUAL( fullModel.segments.size(), 2u );
    BOOST_CHECK_EQUAL( fullModel.vias.size(), 1u );
    BOOST_CHECK_EQUAL( fullModel.polygons.size(), 1u );
    BOOST_CHECK_EQUAL( fullModel.ports.size(), 2u );

    // Verify dielectric FR4 properties were extracted from BOARD_STACKUP
    bool foundFr4 = false;
    for( const OPENEMS::STACKUP_LAYER& sl : fullModel.stackup )
    {
        if( sl.kind == OPENEMS::STACKUP_LAYER::KIND::DIELECTRIC )
        {
            BOOST_CHECK_CLOSE( sl.epsilonR, 4.4, 2.0 );
            BOOST_CHECK_CLOSE( sl.lossTangent, 0.02, 5.0 );
            BOOST_CHECK_CLOSE( sl.thicknessMm, 0.80, 5.0 );
            foundFr4 = true;
        }
    }
    BOOST_CHECK( foundFr4 );

    // Verify strictly monotonic graded mesh lines
    for( size_t i = 1; i < fullModel.mesh.xLinesMm.size(); ++i )
        BOOST_CHECK_GT( fullModel.mesh.xLinesMm[i], fullModel.mesh.xLinesMm[i - 1] );
    for( size_t j = 1; j < fullModel.mesh.yLinesMm.size(); ++j )
        BOOST_CHECK_GT( fullModel.mesh.yLinesMm[j], fullModel.mesh.yLinesMm[j - 1] );
    for( size_t k = 1; k < fullModel.mesh.zLinesMm.size(); ++k )
        BOOST_CHECK_GT( fullModel.mesh.zLinesMm[k], fullModel.mesh.zLinesMm[k - 1] );

    // 2. Selected-items extraction (only the 50-ohm track; aux track & via excluded, GND zone included)
    OPENEMS::PROJECT_SETUP selSetup;
    selSetup.scope = OPENEMS::SIM_SCOPE::SELECTED_ITEMS;

    OPENEMS::BOARD_EM_MODEL selModel;
    std::vector<const EDA_ITEM*> liveSel = { mainTrack };
    BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), selSetup, solver, liveSel, selModel, &err ) );

    BOOST_CHECK_EQUAL( selModel.segments.size(), 1u );
    BOOST_CHECK_EQUAL( selModel.segments[0].netName, "RF_50" );
    BOOST_CHECK_EQUAL( selModel.vias.size(), 0u );
    BOOST_CHECK_EQUAL( selModel.polygons.size(), 1u ); // Reference GND zone preserved
    BOOST_CHECK_EQUAL( selModel.ports.size(), 2u );
}


BOOST_AUTO_TEST_CASE( CsxCadXmlExportFidelity )
{
    auto board = CreateCanonicalMicrostripBoard();

    OPENEMS::GLOBAL_SETTINGS solver;
    solver.fStartGHz    = 0.5;
    solver.fStopGHz     = 10.0;
    solver.boundaryType = static_cast<int>( OPENEMS::BOUNDARY_TYPE::PML_8 );
    solver.maxTimesteps = 3000;

    OPENEMS::PROJECT_SETUP  setup;
    OPENEMS::BOARD_EM_MODEL model;
    BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, solver, {}, model ) );

    std::string xml = OPENEMS::GenerateCsxCadXml( model, solver );

    BOOST_CHECK( xml.find( "<openEMS>" ) != std::string::npos );
    BOOST_CHECK( xml.find( "</openEMS>" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<FDTD NumberOfTimesteps=\"3000\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<Excitation Type=\"0\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "xmin=\"PML_8\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<ContinuousStructure CoordSystem=\"0\">" ) != std::string::npos );
    BOOST_CHECK( xml.find( "Epsilon=\"4.4000\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<Metal Name=\"copper_F.Cu\">" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<Metal Name=\"vias\">" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<LumpedElement Name=\"port_1_R\" R=\"50.0000\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<Excitation Name=\"port_1_excite\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<ProbeBox Name=\"port_1_ut\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<RectilinearGrid DeltaUnit=\"0.001\"" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<XLines>" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<YLines>" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<ZLines>" ) != std::string::npos );

    auto tmpXml = std::filesystem::temp_directory_path() / "qa_pcbnew_openems_test.xml";
    BOOST_REQUIRE( OPENEMS::WriteCsxCadXmlFile( tmpXml.string(), model, solver ) );
    BOOST_CHECK( std::filesystem::exists( tmpXml ) );
    BOOST_CHECK_GT( std::filesystem::file_size( tmpXml ), 500u );
    std::filesystem::remove( tmpXml );
}


BOOST_AUTO_TEST_CASE( ProjectSidecarAndSettingsPersistence )
{
    OPENEMS::GLOBAL_SETTINGS invalid;
    invalid.fStartGHz = 10.0;
    invalid.fStopGHz  = 5.0;
    std::string err;
    BOOST_CHECK( !invalid.Validate( err ) );
    BOOST_CHECK( !err.empty() );

    OPENEMS::PROJECT_SETUP out;
    out.scope                   = OPENEMS::SIM_SCOPE::SELECTED_ITEMS;
    out.selectedItemUuids       = { "uuid-track-1", "uuid-via-2" };
    out.selectedNetNames        = { "RF_50" };
    out.useGlobalSolverSettings = false;
    out.solver.backend          = static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
    out.solver.cpuThreads       = 8;
    out.solver.gpuDeviceIndex   = 0;
    out.solver.fStartGHz        = 0.2;
    out.solver.fStopGHz         = 12.0;
    out.solver.boundaryType     = static_cast<int>( OPENEMS::BOUNDARY_TYPE::MUR );
    out.solver.endCriteriaDb    = -45.0;
    out.solver.maxTimesteps     = 5000;

    OPENEMS::PORT_CONFIG p;
    p.id           = 1;
    p.name         = "RF_IN";
    p.xMm          = 4.0;
    p.yMm          = -6.0;
    p.widthMm      = 1.5;
    p.lengthMm     = 0.8;
    p.impedanceOhm = 50.0;
    p.active       = true;
    out.ports.push_back( p );

    auto tmpFile = std::filesystem::temp_directory_path() / "qa_pcbnew_openems_setup.kicad_ems";
    BOOST_REQUIRE( out.SaveToFile( tmpFile.string(), &err ) );

    OPENEMS::PROJECT_SETUP in;
    BOOST_REQUIRE_MESSAGE( in.LoadFromFile( tmpFile.string(), &err ), err );

    BOOST_CHECK_EQUAL( static_cast<int>( in.scope ), static_cast<int>( OPENEMS::SIM_SCOPE::SELECTED_ITEMS ) );
    BOOST_CHECK_EQUAL( in.selectedItemUuids.size(), 2u );
    BOOST_CHECK_EQUAL( in.selectedNetNames.size(), 1u );
    BOOST_CHECK_EQUAL( in.ports.size(), 1u );
    BOOST_CHECK_EQUAL( in.ports[0].name, "RF_IN" );
    BOOST_CHECK_CLOSE( in.ports[0].impedanceOhm, 50.0, 1e-6 );
    BOOST_CHECK_EQUAL( in.solver.backend, static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL ) );
    BOOST_CHECK_EQUAL( in.solver.cpuThreads, 8 );
    BOOST_CHECK_CLOSE( in.solver.fStopGHz, 12.0, 1e-6 );
    BOOST_CHECK_EQUAL( in.solver.boundaryType, static_cast<int>( OPENEMS::BOUNDARY_TYPE::MUR ) );
    BOOST_CHECK_EQUAL( in.solver.maxTimesteps, 5000 );

    std::filesystem::remove( tmpFile );
}


BOOST_AUTO_TEST_CASE( RealCpuAndGpuFdtdExecutionAndNumericalAgreement )
{
    PCB_TRACK* mainTrack = nullptr;
    auto       board     = CreateCanonicalMicrostripBoard( &mainTrack );

    OPENEMS::GLOBAL_SETTINGS cfg;
    cfg.fStartGHz        = 0.5;
    cfg.fStopGHz         = 6.0;
    cfg.freqPoints       = 56;
    cfg.meshDensity      = static_cast<int>( OPENEMS::MESH_DENSITY::MEDIUM );
    cfg.gradedMeshRatio  = 1.4;
    cfg.airboxPaddingMm  = 3.0;
    cfg.boundaryType     = static_cast<int>( OPENEMS::BOUNDARY_TYPE::PML_8 );
    cfg.endCriteriaDb    = -40.0;
    cfg.maxTimesteps     = 2000;
    cfg.gpuAutoFallback  = false; // Strictly verify genuine GPU execution without silent fallback

    OPENEMS::PROJECT_SETUP setup;
    setup.scope = OPENEMS::SIM_SCOPE::SELECTED_ITEMS;

    OPENEMS::BOARD_EM_MODEL model;
    BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, cfg, { mainTrack }, model ) );
    BOOST_REQUIRE_EQUAL( model.ports.size(), 2u );

    // 1. CPU Single-thread run
    cfg.backend = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_SINGLE );
    OPENEMS::SIMULATION_RESULT cpu1 = OPENEMS::RunFdtdSimulation( model, cfg );
    BOOST_REQUIRE_MESSAGE( cpu1.success, cpu1.errorMessage );
    BOOST_CHECK_EQUAL( static_cast<int>( cpu1.executedBackend ),
                       static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_SINGLE ) );
    BOOST_CHECK_GT( cpu1.mSamplesPerSec, 1.0 );
    BOOST_CHECK_EQUAL( cpu1.freqsGHz.size(), 56u );
    BOOST_CHECK( !cpu1.fieldSliceXY.empty() );

    // 2. CPU Multi-thread run
    cfg.backend    = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    cfg.cpuThreads = 4;
    OPENEMS::SIMULATION_RESULT cpuMt = OPENEMS::RunFdtdSimulation( model, cfg );
    BOOST_REQUIRE_MESSAGE( cpuMt.success, cpuMt.errorMessage );
    BOOST_CHECK_EQUAL( static_cast<int>( cpuMt.executedBackend ),
                       static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI ) );

    // CPU Single vs CPU Multi exact numerical agreement
    double maxCpuDiffS11 = 0.0;
    double maxCpuDiffS21 = 0.0;
    for( size_t i = 0; i < cpu1.s11Db.size(); ++i )
    {
        maxCpuDiffS11 = std::max( maxCpuDiffS11, std::abs( cpu1.s11Db[i] - cpuMt.s11Db[i] ) );
        maxCpuDiffS21 = std::max( maxCpuDiffS21, std::abs( cpu1.s21Db[i] - cpuMt.s21Db[i] ) );
    }
    BOOST_CHECK_LT( maxCpuDiffS11, 1e-3 );
    BOOST_CHECK_LT( maxCpuDiffS21, 1e-3 );

    // Physics verification on 50-ohm microstrip: passive, transmitting, and reciprocal
    double maxS21Db = *std::max_element( cpu1.s21Db.begin(), cpu1.s21Db.end() );
    double minS11Db = *std::min_element( cpu1.s11Db.begin(), cpu1.s11Db.end() );
    BOOST_CHECK_GT( maxS21Db, -6.0 );
    BOOST_CHECK_LT( minS11Db, -8.0 );
    BOOST_CHECK_LT( cpu1.reciprocityMaxErr, 0.05 );

    for( size_t i = 0; i < cpu1.sMatrix.size(); ++i )
    {
        double p11 = std::norm( cpu1.sMatrix[i][0] );
        double p12 = std::norm( cpu1.sMatrix[i][1] );
        double p21 = std::norm( cpu1.sMatrix[i][2] );
        double p22 = std::norm( cpu1.sMatrix[i][3] );
        BOOST_CHECK_LE( p11 + p21, 1.05 );
        BOOST_CHECK_LE( p12 + p22, 1.05 );
    }

    // Export Touchstone .s2p and verify
    auto tmpS2p = std::filesystem::temp_directory_path() / "qa_pcbnew_openems_test.s2p";
    BOOST_REQUIRE( OPENEMS::WriteTouchstoneFile( tmpS2p.string(), cpu1.freqsGHz, cpu1.sMatrix, 2, 50.0, true ) );
    BOOST_CHECK( std::filesystem::exists( tmpS2p ) );
    BOOST_CHECK_GT( std::filesystem::file_size( tmpS2p ), 400u );
    std::filesystem::remove( tmpS2p );

    // 3. GPU Accelerated (OpenCL) run & CPU vs GPU numerical agreement
    auto gpuDevs = OPENEMS::EnumerateGpuDevices();
    std::cout << "[openEMS QA] Mesh: " << cpu1.nx << "x" << cpu1.ny << "x" << cpu1.nz
              << " (" << cpu1.totalCells << " cells, " << cpu1.stepsExecuted << " steps)\n"
              << "[openEMS QA] CPU (1 thread): " << cpu1.elapsedMs << " ms (" << cpu1.mSamplesPerSec << " MSamples/s)\n"
              << "[openEMS QA] CPU (4 threads): " << cpuMt.elapsedMs << " ms (" << cpuMt.mSamplesPerSec << " MSamples/s)\n"
              << "[openEMS QA] Detected OpenCL GPUs: " << gpuDevs.size() << "\n";

    if( !gpuDevs.empty() )
    {
        cfg.backend        = static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
        cfg.gpuDeviceIndex = 0;

        OPENEMS::SIMULATION_RESULT gpuRes = OPENEMS::RunFdtdSimulation( model, cfg );
        BOOST_REQUIRE_MESSAGE( gpuRes.success, gpuRes.errorMessage );
        BOOST_CHECK_EQUAL( static_cast<int>( gpuRes.executedBackend ),
                           static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL ) );
        BOOST_CHECK( !gpuRes.usedFallback );
        BOOST_CHECK( !gpuRes.executedDeviceName.empty() );

        double maxGpuDiffS11Db = 0.0;
        double maxGpuDiffS21Db = 0.0;
        double maxComplexDiff  = 0.0;

        for( size_t i = 0; i < cpu1.s11Db.size(); ++i )
        {
            maxGpuDiffS11Db = std::max( maxGpuDiffS11Db, std::abs( cpu1.s11Db[i] - gpuRes.s11Db[i] ) );
            maxGpuDiffS21Db = std::max( maxGpuDiffS21Db, std::abs( cpu1.s21Db[i] - gpuRes.s21Db[i] ) );
            for( int k = 0; k < 4; ++k )
                maxComplexDiff = std::max( maxComplexDiff, std::abs( cpu1.sMatrix[i][k] - gpuRes.sMatrix[i][k] ) );
        }

        std::cout << "[openEMS QA] GPU (" << gpuRes.executedDeviceName << "): "
                  << gpuRes.elapsedMs << " ms (" << gpuRes.mSamplesPerSec << " MSamples/s, "
                  << ( cpu1.elapsedMs / std::max( 0.01, gpuRes.elapsedMs ) ) << "x vs CPU-1T)\n"
                  << "[openEMS QA] CPU vs GPU max |dS11|=" << maxGpuDiffS11Db
                  << " dB, max |dS21|=" << maxGpuDiffS21Db
                  << " dB, max |dS_complex(4x)|=" << maxComplexDiff
                  << ", reciprocity |S12-S21|=" << gpuRes.reciprocityMaxErr << "\n";

        BOOST_CHECK_LT( maxGpuDiffS11Db, 0.05 );
        BOOST_CHECK_LT( maxGpuDiffS21Db, 0.05 );
        BOOST_CHECK_LT( maxComplexDiff, 1e-3 );
        BOOST_CHECK_LT( gpuRes.reciprocityMaxErr, 0.05 );

        // High-resolution FINE mesh RTX 5080 benchmark (demonstrating large-grid GPU scaling)
        OPENEMS::GLOBAL_SETTINGS fineCfg = cfg;
        fineCfg.fStopGHz                 = 10.0;
        fineCfg.meshDensity              = static_cast<int>( OPENEMS::MESH_DENSITY::FINE );
        fineCfg.maxTimesteps             = 2400;
        fineCfg.endCriteriaDb            = -50.0;

        OPENEMS::BOARD_EM_MODEL fineModel;
        BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, fineCfg, { mainTrack }, fineModel ) );

        fineCfg.backend    = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
        fineCfg.cpuThreads = 4;
        OPENEMS::SIMULATION_RESULT fineCpu = OPENEMS::RunFdtdSimulation( fineModel, fineCfg );
        BOOST_REQUIRE_MESSAGE( fineCpu.success, fineCpu.errorMessage );

        fineCfg.backend = static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
        OPENEMS::SIMULATION_RESULT fineGpu = OPENEMS::RunFdtdSimulation( fineModel, fineCfg );
        BOOST_REQUIRE_MESSAGE( fineGpu.success, fineGpu.errorMessage );
        BOOST_CHECK( !fineGpu.usedFallback );

        double fineMaxComplexDiff = 0.0;
        for( size_t i = 0; i < fineCpu.sMatrix.size(); ++i )
        {
            for( int k = 0; k < 4; ++k )
                fineMaxComplexDiff = std::max( fineMaxComplexDiff, std::abs( fineCpu.sMatrix[i][k] - fineGpu.sMatrix[i][k] ) );
        }
        BOOST_CHECK_LT( fineMaxComplexDiff, 1e-3 );
        BOOST_CHECK_LT( fineGpu.reciprocityMaxErr, 0.05 );

        std::cout << "[openEMS QA FINE] Mesh: " << fineGpu.nx << "x" << fineGpu.ny << "x" << fineGpu.nz
                  << " (" << fineGpu.totalCells << " cells, " << fineGpu.stepsExecuted << " steps)\n"
                  << "[openEMS QA FINE] CPU (4 threads): " << fineCpu.elapsedMs << " ms ("
                  << fineCpu.mSamplesPerSec << " MSamples/s)\n"
                  << "[openEMS QA FINE] GPU (" << fineGpu.executedDeviceName << "): "
                  << fineGpu.elapsedMs << " ms (" << fineGpu.mSamplesPerSec << " MSamples/s, "
                  << ( fineCpu.elapsedMs / std::max( 0.01, fineGpu.elapsedMs ) ) << "x vs CPU-4T)\n"
                  << "[openEMS QA FINE] CPU vs GPU max |dS_complex(4x)|=" << fineMaxComplexDiff
                  << ", reciprocity |S12-S21|=" << fineGpu.reciprocityMaxErr << "\n";
    }
}


BOOST_AUTO_TEST_CASE( RealKiCadRepoBoardIssue6260 )
{
    PCB_IO_KICAD_SEXPR     io;
    std::string            boardPath = KI_TEST::GetPcbnewTestDataDir() + "issue6260.kicad_pcb";
    std::unique_ptr<BOARD> board( io.LoadBoard( boardPath, nullptr ) );
    BOOST_REQUIRE_MESSAGE( board != nullptr, "Failed to load repo board: " + boardPath );

    // Find a representative signal track (>= 4 mm) on the real KiCad board
    const PCB_TRACK* chosenTrack = nullptr;
    double           bestLenMm   = 0.0;

    for( const PCB_TRACK* t : board->Tracks() )
    {
        if( !t || t->Type() != PCB_TRACE_T )
            continue;

        std::string net = t->GetNetname().ToStdString();
        if( net.find( "GND" ) != std::string::npos || net.find( "gnd" ) != std::string::npos )
            continue;

        double lenMm = pcbIUScale.IUTomm( t->GetLength() );
        if( lenMm >= 4.0 && lenMm <= 35.0 && lenMm > bestLenMm )
        {
            bestLenMm   = lenMm;
            chosenTrack = t;
        }
    }

    BOOST_REQUIRE_MESSAGE( chosenTrack != nullptr, "No suitable signal track found in issue6260.kicad_pcb" );

    OPENEMS::GLOBAL_SETTINGS cfg;
    cfg.fStartGHz        = 0.5;
    cfg.fStopGHz         = 5.0;
    cfg.freqPoints       = 46;
    cfg.meshDensity      = static_cast<int>( OPENEMS::MESH_DENSITY::COARSE );
    cfg.gradedMeshRatio  = 1.45;
    cfg.airboxPaddingMm  = 2.0;
    cfg.boundaryType     = static_cast<int>( OPENEMS::BOUNDARY_TYPE::PML_8 );
    cfg.endCriteriaDb    = -35.0;
    cfg.maxTimesteps     = 1400;
    cfg.gpuAutoFallback  = false;

    OPENEMS::PROJECT_SETUP setup;
    setup.scope = OPENEMS::SIM_SCOPE::SELECTED_ITEMS;

    OPENEMS::BOARD_EM_MODEL model;
    std::string             err;
    BOOST_REQUIRE_MESSAGE( OPENEMS::ExtractBoardEmModel( board.get(), setup, cfg, { chosenTrack }, model, &err ),
                           err );
    BOOST_CHECK_GE( model.stackup.size(), 3u );
    BOOST_CHECK_EQUAL( model.segments.size(), 1u );
    BOOST_REQUIRE_EQUAL( model.ports.size(), 2u );

    std::string xml = OPENEMS::GenerateCsxCadXml( model, cfg );
    BOOST_CHECK( xml.find( "<openEMS>" ) != std::string::npos );
    BOOST_CHECK( xml.find( "<RectilinearGrid DeltaUnit=\"0.001\"" ) != std::string::npos );

    cfg.backend    = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    cfg.cpuThreads = 4;
    OPENEMS::SIMULATION_RESULT cpuRes = OPENEMS::RunFdtdSimulation( model, cfg );
    BOOST_REQUIRE_MESSAGE( cpuRes.success, cpuRes.errorMessage );
    BOOST_CHECK_LT( cpuRes.reciprocityMaxErr, 0.05 );

    for( size_t i = 0; i < cpuRes.sMatrix.size(); ++i )
    {
        BOOST_CHECK_LE( std::norm( cpuRes.sMatrix[i][0] ) + std::norm( cpuRes.sMatrix[i][2] ), 1.05 );
        BOOST_CHECK_LE( std::norm( cpuRes.sMatrix[i][1] ) + std::norm( cpuRes.sMatrix[i][3] ), 1.05 );
    }

    auto gpuDevs = OPENEMS::EnumerateGpuDevices();
    if( !gpuDevs.empty() )
    {
        cfg.backend        = static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
        cfg.gpuDeviceIndex = 0;
        OPENEMS::SIMULATION_RESULT gpuRes = OPENEMS::RunFdtdSimulation( model, cfg );
        BOOST_REQUIRE_MESSAGE( gpuRes.success, gpuRes.errorMessage );
        BOOST_CHECK( !gpuRes.usedFallback );
        BOOST_CHECK_LT( gpuRes.reciprocityMaxErr, 0.05 );

        double maxComplexDiff = 0.0;
        for( size_t i = 0; i < cpuRes.sMatrix.size(); ++i )
        {
            for( int k = 0; k < 4; ++k )
                maxComplexDiff = std::max( maxComplexDiff, std::abs( cpuRes.sMatrix[i][k] - gpuRes.sMatrix[i][k] ) );
        }

        std::cout << "[openEMS QA issue6260] Track net=" << model.segments[0].netName
                  << " len=" << bestLenMm << " mm, mesh=" << gpuRes.nx << "x" << gpuRes.ny << "x" << gpuRes.nz
                  << " (" << gpuRes.totalCells << " cells)\n"
                  << "[openEMS QA issue6260] CPU-4T: " << cpuRes.elapsedMs << " ms ("
                  << cpuRes.mSamplesPerSec << " MSamples/s) | GPU: " << gpuRes.elapsedMs << " ms ("
                  << gpuRes.mSamplesPerSec << " MSamples/s, "
                  << ( cpuRes.elapsedMs / std::max( 0.01, gpuRes.elapsedMs ) ) << "x)\n"
                  << "[openEMS QA issue6260] max |dS_complex(4x)|=" << maxComplexDiff
                  << ", reciprocity=" << gpuRes.reciprocityMaxErr << "\n";

        BOOST_CHECK_LT( maxComplexDiff, 1e-3 );
    }
}


BOOST_AUTO_TEST_CASE( BoundaryConditionsAndGpuFallback )
{
    PCB_TRACK* mainTrack = nullptr;
    auto       board     = CreateCanonicalMicrostripBoard( &mainTrack );

    OPENEMS::PROJECT_SETUP setup;
    setup.scope = OPENEMS::SIM_SCOPE::SELECTED_ITEMS;

    OPENEMS::GLOBAL_SETTINGS baseCfg;
    baseCfg.backend         = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    baseCfg.cpuThreads      = 4;
    baseCfg.fStartGHz       = 0.5;
    baseCfg.fStopGHz        = 5.0;
    baseCfg.freqPoints      = 21;
    baseCfg.meshDensity     = static_cast<int>( OPENEMS::MESH_DENSITY::COARSE );
    baseCfg.gradedMeshRatio = 1.45;
    baseCfg.airboxPaddingMm = 2.5;
    baseCfg.endCriteriaDb   = -80.0; // Run fixed step budget past pulse peak so energy decay comparison is direct
    baseCfg.maxTimesteps    = 1600;

    auto runWithBc = [&]( OPENEMS::BOUNDARY_TYPE aBc, OPENEMS::COMPUTE_BACKEND aBackend )
    {
        OPENEMS::GLOBAL_SETTINGS c = baseCfg;
        c.boundaryType             = static_cast<int>( aBc );
        c.backend                  = static_cast<int>( aBackend );
        c.gpuAutoFallback          = false;
        OPENEMS::BOARD_EM_MODEL m;
        BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, c, { mainTrack }, m ) );
        return OPENEMS::RunFdtdSimulation( m, c );
    };

    OPENEMS::SIMULATION_RESULT pmlCpu = runWithBc( OPENEMS::BOUNDARY_TYPE::PML_8, OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    OPENEMS::SIMULATION_RESULT murCpu = runWithBc( OPENEMS::BOUNDARY_TYPE::MUR, OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    OPENEMS::SIMULATION_RESULT pecCpu = runWithBc( OPENEMS::BOUNDARY_TYPE::PEC, OPENEMS::COMPUTE_BACKEND::CPU_MULTI );
    OPENEMS::SIMULATION_RESULT pmcCpu = runWithBc( OPENEMS::BOUNDARY_TYPE::PMC, OPENEMS::COMPUTE_BACKEND::CPU_MULTI );

    BOOST_REQUIRE_MESSAGE( pmlCpu.success, pmlCpu.errorMessage );
    BOOST_REQUIRE_MESSAGE( murCpu.success, murCpu.errorMessage );
    BOOST_REQUIRE_MESSAGE( pecCpu.success, pecCpu.errorMessage );
    BOOST_REQUIRE_MESSAGE( pmcCpu.success, pmcCpu.errorMessage );

    // Lossless PEC cavity traps more energy after fixed steps than absorbing PML_8 / MUR boundaries
    BOOST_CHECK_GT( pecCpu.finalEnergyDb, pmlCpu.finalEnergyDb );
    BOOST_CHECK_GT( pecCpu.finalEnergyDb, murCpu.finalEnergyDb );

    // Verify GPU Mur ABC matches CPU Mur ABC algebraically
    auto gpuDevs = OPENEMS::EnumerateGpuDevices();
    if( !gpuDevs.empty() )
    {
        OPENEMS::SIMULATION_RESULT murGpu = runWithBc( OPENEMS::BOUNDARY_TYPE::MUR, OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
        BOOST_REQUIRE_MESSAGE( murGpu.success, murGpu.errorMessage );
        BOOST_CHECK( !murGpu.usedFallback );

        double maxMurDiff = 0.0;
        for( size_t i = 0; i < murCpu.sMatrix.size(); ++i )
        {
            for( int k = 0; k < 4; ++k )
                maxMurDiff = std::max( maxMurDiff, std::abs( murCpu.sMatrix[i][k] - murGpu.sMatrix[i][k] ) );
        }
        std::cout << "[openEMS QA BC] PML_8=" << pmlCpu.finalEnergyDb << " dB, MUR=" << murCpu.finalEnergyDb
                  << " dB, PEC=" << pecCpu.finalEnergyDb << " dB, PMC=" << pmcCpu.finalEnergyDb
                  << " dB | MUR CPU vs GPU max |dS|=" << maxMurDiff << "\n";
        BOOST_CHECK_LT( maxMurDiff, 1e-3 );
    }

    // Verify GPU unavailable / invalid device index fallback behavior
    OPENEMS::GLOBAL_SETTINGS fbCfg = baseCfg;
    fbCfg.backend                  = static_cast<int>( OPENEMS::COMPUTE_BACKEND::GPU_OPENCL );
    fbCfg.gpuDeviceIndex           = 99;
    fbCfg.maxTimesteps             = 200;

    OPENEMS::BOARD_EM_MODEL fbModel;
    BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, fbCfg, { mainTrack }, fbModel ) );

    fbCfg.gpuAutoFallback = false;
    OPENEMS::SIMULATION_RESULT noFb = OPENEMS::RunFdtdSimulation( fbModel, fbCfg );
    BOOST_CHECK( !noFb.success );
    BOOST_CHECK( !noFb.errorMessage.empty() );

    fbCfg.gpuAutoFallback = true;
    OPENEMS::SIMULATION_RESULT withFb = OPENEMS::RunFdtdSimulation( fbModel, fbCfg );
    BOOST_REQUIRE_MESSAGE( withFb.success, withFb.errorMessage );
    BOOST_CHECK( withFb.usedFallback );
    BOOST_CHECK_EQUAL( static_cast<int>( withFb.executedBackend ),
                       static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_MULTI ) );
}


BOOST_AUTO_TEST_CASE( ErrorHandlingAndCancellation )
{
    OPENEMS::BOARD_EM_MODEL emptyModel;
    OPENEMS::GLOBAL_SETTINGS cfg;

    OPENEMS::SIMULATION_RESULT res = OPENEMS::RunFdtdSimulation( emptyModel, cfg );
    BOOST_CHECK( !res.success );
    BOOST_CHECK( !res.errorMessage.empty() );

    auto board = CreateCanonicalMicrostripBoard();
    OPENEMS::PROJECT_SETUP  setup;
    OPENEMS::BOARD_EM_MODEL model;
    BOOST_REQUIRE( OPENEMS::ExtractBoardEmModel( board.get(), setup, cfg, {}, model ) );

    cfg.backend = static_cast<int>( OPENEMS::COMPUTE_BACKEND::CPU_SINGLE );
    std::atomic<bool> cancelFlag{ true };
    OPENEMS::SIMULATION_RESULT cancelled = OPENEMS::RunFdtdSimulation( model, cfg, &cancelFlag );
    BOOST_CHECK( !cancelled.success );
    BOOST_CHECK( cancelled.errorMessage.find( "cancelled" ) != std::string::npos );
}


BOOST_AUTO_TEST_SUITE_END()
