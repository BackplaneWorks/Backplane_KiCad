/*
 * This program source code file is part of Backplane KiCad, a free EDA CAD application.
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

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <multiboard/mb_assembly_solver.h>
#include <multiboard/mb_discovery.h>
#include <multiboard/mb_eco.h>
#include <multiboard/mb_erc.h>
#include <multiboard/mb_types.h>

#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>

using namespace MULTIBOARD;

namespace
{

struct TEMP_WORKSPACE
{
    std::filesystem::path dir;

    TEMP_WORKSPACE()
    {
        dir = std::filesystem::temp_directory_path()
              / ( "kicad-qa-multiboard-"
                  + std::to_string( std::chrono::steady_clock::now().time_since_epoch().count() ) );
        std::filesystem::create_directories( dir );
    }

    ~TEMP_WORKSPACE()
    {
        std::error_code ec;
        std::filesystem::remove_all( dir, ec );
    }

    std::filesystem::path WriteFile( const std::string& aRel, const std::string& aContent ) const
    {
        auto p = dir / aRel;
        std::filesystem::create_directories( p.parent_path() );
        std::ofstream out( p, std::ios::binary | std::ios::trunc );
        out << aContent;
        return p;
    }
};

std::string MakeSampleBoardPcb( const std::string& aConnRef, double aConnX, double aConnY,
                                const std::string& aSide, const std::vector<std::string>& aPinNets,
                                double aBoardW = 60.0, double aBoardH = 40.0 )
{
    std::ostringstream out;
    out << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n";
    out << "  (general (thickness 1.6))\n";
    out << "  (net 0 \"\")\n";
    for( size_t i = 0; i < aPinNets.size(); ++i )
    {
        if( !aPinNets[i].empty() )
            out << "  (net " << ( i + 1 ) << " \"" << aPinNets[i] << "\")\n";
    }
    out << "  (gr_rect (start 0 0) (end " << aBoardW << " " << aBoardH
        << ") (layer \"Edge.Cuts\"))\n";
    out << "  (footprint \"Connector_PinHeader_2.54mm:PinHeader_1x04_P2.54mm_Vertical\"\n";
    out << "    (layer \"" << ( aSide == "bottom" ? "B.Cu" : "F.Cu" ) << "\")\n";
    out << "    (at " << aConnX << " " << aConnY << " 0)\n";
    out << "    (property \"Reference\" \"" << aConnRef << "\")\n";
    out << "    (property \"Value\" \"Mezz_Conn\")\n";
    for( size_t i = 0; i < aPinNets.size(); ++i )
    {
        out << "    (pad \"" << ( i + 1 ) << "\" thru_hole circle (at 0 " << ( i * 2.54 )
            << ") (size 1.7 1.7) (drill 1.0) (layers \"*.Cu\" \"*.Mask\")";
        if( !aPinNets[i].empty() )
            out << " (net " << ( i + 1 ) << " \"" << aPinNets[i] << "\")";
        out << ")\n";
    }
    out << "  )\n";
    out << "  (footprint \"Package_QFP:LQFP-32_7x7mm_P0.8mm\"\n";
    out << "    (layer \"F.Cu\")\n";
    out << "    (at 20 20 0)\n";
    out << "    (property \"Reference\" \"U1\")\n";
    out << "    (property \"Value\" \"STM32G431\")\n";
    out << "    (pad \"1\" smd rect (at -3 -3) (size 1 1) (layers \"F.Cu\"))\n";
    out << "    (pad \"2\" smd rect (at 3 3) (size 1 1) (layers \"F.Cu\"))\n";
    out << "  )\n";
    out << ")\n";
    return out.str();
}

} // namespace

BOOST_AUTO_TEST_SUITE( MultiBoard )

BOOST_AUTO_TEST_CASE( SExprRoundTripSchematicAndAssembly )
{
    TEMP_WORKSPACE ws;
    MB_SCHEMATIC   sch;
    sch.title = "Dual-Board Sensor System";
    sch.assembly_path = "system.kicad_mbasm";

    MB_MODULE m1;
    m1.id = "motherboard";
    m1.title = "Main Controller";
    m1.pcb_path = "motherboard/motherboard.kicad_pcb";
    m1.sch_x_mm = 15.0;
    m1.sch_y_mm = 25.0;
    MB_BOARD_ENTRY e1;
    e1.reference = "J1";
    e1.value = "Conn_01x04";
    e1.pins = { { "1", "P1", "+3V3", PIN_ELECTRICAL_TYPE::POWER_IN, 0, 0 },
                { "2", "P2", "GND", PIN_ELECTRICAL_TYPE::GROUND, 0, 2.54 } };
    m1.entries.push_back( e1 );
    sch.modules.push_back( m1 );

    MB_CONNECTION c;
    c.id = "CONN_1";
    c.label = "POWER_BUS";
    c.type = CONN_TYPE::CABLE;
    c.from_module = "motherboard";
    c.from_entry = "J1";
    c.to_module = "daughter";
    c.to_entry = "J1";
    c.cable_length_mm = 120.0;
    c.wire_gauge = "24AWG";
    c.pin_mappings.push_back( { "1", "1", "+3V3", "+3V3", "+3V3", false, ERC_CODE::OK } );
    sch.connections.push_back( c );

    const auto schPath = ws.dir / "test.kicad_mbsch";
    sch.Save( schPath );
    const MB_SCHEMATIC loaded = MB_SCHEMATIC::Load( schPath );

    BOOST_CHECK_EQUAL( loaded.title, "Dual-Board Sensor System" );
    BOOST_REQUIRE_EQUAL( loaded.modules.size(), 1u );
    BOOST_CHECK_EQUAL( loaded.modules[0].entries[0].pins.size(), 2u );
    BOOST_REQUIRE_EQUAL( loaded.connections.size(), 1u );
    BOOST_CHECK( loaded.connections[0].type == CONN_TYPE::CABLE );
    BOOST_CHECK_CLOSE( loaded.connections[0].cable_length_mm, 120.0, 1e-3 );

    MB_ASSEMBLY asmb;
    asmb.name = "mezzanine_stack";
    asmb.schematic_path = "test.kicad_mbsch";
    asmb.instances.push_back( { "motherboard", "motherboard", "mb.kicad_pcb", true, {} } );
    asmb.mates.push_back( { "MATE_1", "motherboard", "J1", "daughter", "J1", 10.0, 0.5, -0.5, true, 90.0 } );

    const auto asmPath = ws.dir / "test.kicad_mbasm";
    asmb.Save( asmPath );
    const MB_ASSEMBLY loadedAsm = MB_ASSEMBLY::Load( asmPath );
    BOOST_CHECK_EQUAL( loadedAsm.name, "mezzanine_stack" );
    BOOST_REQUIRE_EQUAL( loadedAsm.mates.size(), 1u );
    BOOST_CHECK_CLOSE( loadedAsm.mates[0].standoff_mm, 10.0, 1e-3 );
    BOOST_CHECK_EQUAL( loadedAsm.mates[0].flip, true );
    BOOST_CHECK_CLOSE( loadedAsm.mates[0].rotate_deg, 90.0, 1e-3 );
}

BOOST_AUTO_TEST_CASE( DiscoveryAndAllSixCrossBoardErcChecks )
{
    TEMP_WORKSPACE ws;
    const auto     mbPcb = ws.WriteFile(
            "mb/motherboard.kicad_pcb",
            MakeSampleBoardPcb( "J1", 40.0, 15.0, "top", { "+3V3", "I2C_SDA", "I2C_SCL", "GND" } ) );
    const auto dbPcb = ws.WriteFile(
            "db/sensor.kicad_pcb",
            MakeSampleBoardPcb( "J1", 10.0, 15.0, "bottom",
                                { "GND", "I2C_SCL", "I2C_SDA", "+3V3" } ) ); // Reversed!

    MB_SCHEMATIC sch;
    sch.base_dir = ws.dir;
    sch.title = "ERC Verification";
    sch.modules.push_back( DiscoverChildModule( mbPcb, ws.dir, "motherboard" ) );
    sch.modules.push_back( DiscoverChildModule( dbPcb, ws.dir, "sensor" ) );

    BOOST_REQUIRE_EQUAL( sch.modules[0].entries.size(), 1u );
    BOOST_CHECK_EQUAL( sch.modules[0].entries[0].reference, "J1" );
    BOOST_CHECK_EQUAL( sch.modules[0].entries[0].pins.size(), 4u );

    MB_CONNECTION conn;
    conn.id = "CONN_1";
    conn.type = CONN_TYPE::DIRECT;
    conn.from_module = "motherboard";
    conn.from_entry = "J1";
    conn.to_module = "sensor";
    conn.to_entry = "J1";
    conn.pin_mappings = AutoMapEntryPins( sch.modules[0].entries[0], sch.modules[1].entries[0] );
    sch.connections.push_back( conn );

    // 1. Reversed pinout + Power-to-Ground short + Net conflict
    auto v1 = RunCrossBoardErc( sch, true );
    auto hasCode = [&]( const std::vector<MB_ERC_VIOLATION>& vs, ERC_CODE code )
    {
        for( const auto& v : vs )
            if( v.code == code )
                return true;
        return false;
    };
    BOOST_CHECK( hasCode( v1, ERC_CODE::REVERSED_PINOUT ) );
    BOOST_CHECK( hasCode( v1, ERC_CODE::POWER_GROUND_SHORT ) );
    BOOST_CHECK( hasCode( v1, ERC_CODE::NET_NAME_CONFLICT ) );

    // Reverse pinout fixes all mismatches!
    BOOST_CHECK( ReverseConnectionPinout( sch, "CONN_1" ) );
    auto vFixed = RunCrossBoardErc( sch, true );
    BOOST_CHECK_EQUAL( vFixed.size(), 0u );

    // 2. Stale child board detection when child PCB changes on disk
    ws.WriteFile( "db/sensor.kicad_pcb",
                  MakeSampleBoardPcb( "J1", 10.0, 15.0, "bottom",
                                      { "GND", "I2C_SCL", "SPI_MOSI", "", "+5V" } ) );
    auto vStale = RunCrossBoardErc( sch, true );
    BOOST_CHECK( hasCode( vStale, ERC_CODE::STALE_CHILD_BOARD ) );

    // 3. Import ECO brings in the 5-pin connector -> triggers PIN_COUNT_MISMATCH & UNCONNECTED_MATING_PIN
    auto impEco = ComputeImportEco( sch );
    BOOST_CHECK( !impEco.empty() );
    auto impRes = ApplyEcoActions( sch, impEco );
    BOOST_CHECK_GT( impRes.applied_count, 0 );

    auto vAfterImp = RunCrossBoardErc( sch, true );
    BOOST_CHECK( hasCode( vAfterImp, ERC_CODE::PIN_COUNT_MISMATCH ) );
    BOOST_CHECK( hasCode( vAfterImp, ERC_CODE::UNCONNECTED_MATING_PIN ) );
}

BOOST_AUTO_TEST_CASE( BidirectionalEcoPushUpdatesRealChildPcb )
{
    TEMP_WORKSPACE ws;
    const auto     mbPcb = ws.WriteFile(
            "mb/mb.kicad_pcb",
            MakeSampleBoardPcb( "J1", 30.0, 10.0, "top", { "+3V3", "UART_TX", "GND", "SPI_CLK" } ) );
    const auto dbPcb = ws.WriteFile(
            "db/db.kicad_pcb",
            MakeSampleBoardPcb( "J1", 10.0, 10.0, "bottom", { "+3V3", "UART_RX", "GND", "WRONG_NET" } ) );

    MB_SCHEMATIC sch;
    sch.base_dir = ws.dir;
    sch.modules.push_back( DiscoverChildModule( mbPcb, ws.dir, "mb" ) );
    sch.modules.push_back( DiscoverChildModule( dbPcb, ws.dir, "db" ) );

    MB_CONNECTION conn;
    conn.id = "CONN_1";
    conn.type = CONN_TYPE::DIRECT;
    conn.from_module = "mb";
    conn.from_entry = "J1";
    conn.to_module = "db";
    conn.to_entry = "J1";
    conn.pin_mappings = AutoMapEntryPins( sch.modules[0].entries[0], sch.modules[1].entries[0] );
    conn.pin_mappings[3].system_net = "SPI_CLK";
    sch.connections.push_back( conn );

    // Push ECO should propose updating db:J1.4 from WRONG_NET -> SPI_CLK
    auto pushEco = ComputePushEco( sch );
    BOOST_REQUIRE_EQUAL( pushEco.size(), 1u );
    BOOST_CHECK_EQUAL( pushEco[0].target, "J1.4" );
    BOOST_CHECK_EQUAL( pushEco[0].new_value, "SPI_CLK" );

    auto res = ApplyEcoActions( sch, pushEco );
    BOOST_CHECK_EQUAL( res.applied_count, 1 );
    BOOST_CHECK( res.errors.empty() );

    // Re-discover db.kicad_pcb from disk and verify pad 4 now has SPI_CLK
    const MB_MODULE rediscovered = DiscoverChildModule( dbPcb, ws.dir, "db" );
    const MB_PIN*   p4 = rediscovered.entries[0].FindPin( "4" );
    BOOST_REQUIRE( p4 != nullptr );
    BOOST_CHECK_EQUAL( p4->net_name, "SPI_CLK" );

    // Cross-board ERC is now 100% clean (including UART_TX <-> UART_RX allowed!)
    auto erc = RunCrossBoardErc( sch, true );
    BOOST_CHECK_EQUAL( erc.size(), 0u );
}

BOOST_AUTO_TEST_CASE( ConnectorMateSolverAnd3DCollisionDetection )
{
    TEMP_WORKSPACE ws;
    const auto     mbPcb = ws.WriteFile(
            "mb/mb.kicad_pcb",
            MakeSampleBoardPcb( "J1", 40.0, 15.0, "top", { "+3V3", "GND" }, 80.0, 50.0 ) );
    const auto dbPcb = ws.WriteFile(
            "db/db.kicad_pcb",
            MakeSampleBoardPcb( "J1", 10.0, 15.0, "bottom", { "+3V3", "GND" }, 40.0, 30.0 ) );

    MB_ASSEMBLY asmb;
    asmb.base_dir = ws.dir;
    asmb.name = "mated_stack";
    asmb.instances.push_back( { "mb", "mb", "mb/mb.kicad_pcb", true, {} } );
    asmb.instances.push_back( { "db", "db", "db/db.kicad_pcb", false, {} } );
    asmb.mates.push_back( { "M1", "mb", "J1", "db", "J1", 12.0, 0.0, 0.0, false, 0.0 } );

    std::vector<std::string> errors;
    BOOST_CHECK( ResolveConnectorMates( asmb, errors ) );
    BOOST_CHECK( errors.empty() );

    // At 12mm standoff, daughterboard sits cleanly above motherboard -> 0 collisions
    auto colsClear = CheckAssemblyInterferences( asmb, 0.0 );
    BOOST_CHECK_EQUAL( colsClear.size(), 0u );

    // Collapse standoff to 0.5mm -> board substrates / components collide!
    asmb.mates[0].standoff_mm = 0.5;
    BOOST_CHECK( ResolveConnectorMates( asmb, errors ) );
    auto colsHit = CheckAssemblyInterferences( asmb, 0.0 );
    BOOST_CHECK_GT( colsHit.size(), 0u );

    // Bridge JSON is valid for ASSEMBLY_MANIFEST
    const std::string manifestJson = ToAssemblyManifestJson( asmb );
    BOOST_CHECK( manifestJson.find( "\"mated_stack\"" ) != std::string::npos );
    BOOST_CHECK( manifestJson.find( "\"instances\"" ) != std::string::npos );
}

BOOST_AUTO_TEST_CASE( MissingConnectorKeepsPlacementUntilMateIsRepaired )
{
    TEMP_WORKSPACE ws;
    ws.WriteFile( "base.kicad_pcb", MakeSampleBoardPcb( "J1", 30, 10, "top", { "GND" } ) );
    ws.WriteFile( "child.kicad_pcb", MakeSampleBoardPcb( "J2", 10, 10, "bottom", { "GND" } ) );

    MB_ASSEMBLY assembly;
    assembly.base_dir = ws.dir;
    assembly.instances.push_back( { "base", "base", "base.kicad_pcb", true, {} } );
    assembly.instances.push_back( { "child", "child", "child.kicad_pcb", false, {} } );
    assembly.mates.push_back( { "M1", "base", "J1", "child", "J9", 8, 0, 0, false, 0 } );
    MB_TRANSFORM_3D& child = assembly.instances.back().transform;
    child.translation_mm = { 70, 12, 4 };
    const auto initial = child.translation_mm;

    std::vector<std::string> errors;
    BOOST_CHECK( !ResolveConnectorMates( assembly, errors ) );
    BOOST_REQUIRE_EQUAL( errors.size(), 1u );
    BOOST_CHECK( errors.front().find( "M1" ) != std::string::npos );
    BOOST_CHECK( child.translation_mm == initial );

    assembly.mates.front().to_connector = "J2";
    BOOST_REQUIRE( ResolveConnectorMates( assembly, errors ) );
    BOOST_CHECK( errors.empty() );
    BOOST_CHECK_CLOSE( child.translation_mm[0], 20.0, 1e-8 );
    BOOST_CHECK_SMALL( child.translation_mm[1], 1e-8 );
}

BOOST_AUTO_TEST_CASE( FlipYesMirroredPadToPad3DAlignment )
{
    TEMP_WORKSPACE ws;
    // PinHeader 2x2 (pin 1 at -1.27,0; pin 2 at +1.27,0) on top of mb
    // PinSocket 2x2 mirrored (pin 1 at +1.27,0; pin 2 at -1.27,0) on top of db, mated with flip=true (180 deg Y)
    auto make2x2 = []( const std::string& aRef, double aX, double aY, bool aMirrored )
    {
        double sx = aMirrored ? -1.0 : 1.0;
        std::ostringstream out;
        out << "(kicad_pcb (version 20241229) (generator \"pcbnew\")\n";
        out << "  (general (thickness 1.6))\n  (net 0 \"\")\n  (net 1 \"+3V3\")\n  (net 2 \"GND\")\n";
        out << "  (gr_rect (start 0 0) (end 50 40) (layer \"Edge.Cuts\"))\n";
        out << "  (footprint \"Connector_PinHeader_2.54mm:PinHeader_2x02_P2.54mm_Vertical\"\n";
        out << "    (layer \"F.Cu\") (at " << aX << " " << aY << " 0)\n";
        out << "    (property \"Reference\" \"" << aRef << "\")\n";
        out << "    (pad \"1\" thru_hole circle (at " << ( -1.27 * sx )
            << " 0) (size 1.7 1.7) (net 1 \"+3V3\"))\n";
        out << "    (pad \"2\" thru_hole circle (at " << ( 1.27 * sx )
            << " 0) (size 1.7 1.7) (net 2 \"GND\"))\n";
        out << "  )\n)\n";
        return out.str();
    };

    const auto mbPcb = ws.WriteFile( "mb.kicad_pcb", make2x2( "J1", 25.0, 20.0, false ) );
    const auto dbPcb = ws.WriteFile( "db.kicad_pcb", make2x2( "J1", 10.0, 15.0, true ) );

    MB_SCHEMATIC sch;
    sch.base_dir = ws.dir;
    sch.modules.push_back( DiscoverChildModule( mbPcb, ws.dir, "mb" ) );
    sch.modules.push_back( DiscoverChildModule( dbPcb, ws.dir, "db" ) );

    MB_ASSEMBLY asmb;
    asmb.base_dir = ws.dir;
    asmb.name = "flipped_mate";
    asmb.instances.push_back( { "mb", "mb", "mb.kicad_pcb", true, {} } );
    asmb.instances.push_back( { "db", "db", "db.kicad_pcb", false, {} } );
    asmb.mates.push_back( { "M_FLIP", "mb", "J1", "db", "J1", 10.0, 0.0, 0.0, true, 0.0 } );

    std::vector<std::string> errors;
    BOOST_REQUIRE( ResolveConnectorMates( asmb, errors ) );
    BOOST_CHECK( errors.empty() );

    const auto checks = VerifyMatedPinAlignment( sch, asmb, 0.05 );
    BOOST_REQUIRE_EQUAL( checks.size(), 2u );
    for( const auto& c : checks )
    {
        BOOST_CHECK( c.aligned );
        BOOST_CHECK_SMALL( c.lateral_error_mm, 0.01 );
        BOOST_CHECK_CLOSE( c.z_gap_mm, 10.0, 0.1 );
    }
}

BOOST_AUTO_TEST_CASE( StaleChildFileRejectsEcoPushAndAutoNetInfo )
{
    TEMP_WORKSPACE ws;
    const auto     mbPcb = ws.WriteFile(
            "mb/mb.kicad_pcb",
            MakeSampleBoardPcb( "J1", 30.0, 10.0, "top", { "+3V3", "SENSOR_INT" } ) );
    const auto dbPcb = ws.WriteFile(
            "db/db.kicad_pcb",
            MakeSampleBoardPcb( "J1", 10.0, 10.0, "bottom", { "+3V3", "Net-(J1-Pin_2)" } ) );

    MB_SCHEMATIC sch;
    sch.base_dir = ws.dir;
    sch.modules.push_back( DiscoverChildModule( mbPcb, ws.dir, "mb" ) );
    sch.modules.push_back( DiscoverChildModule( dbPcb, ws.dir, "db" ) );

    MB_CONNECTION conn;
    conn.id = "CONN_1";
    conn.type = CONN_TYPE::DIRECT;
    conn.from_module = "mb";
    conn.from_entry = "J1";
    conn.to_module = "db";
    conn.to_entry = "J1";
    conn.pin_mappings = AutoMapEntryPins( sch.modules[0].entries[0], sch.modules[1].entries[0] );
    sch.connections.push_back( conn );

    // Auto-generated Net-(...) should be INFO (rename candidate), not ERROR
    auto erc = RunCrossBoardErc( sch, true );
    BOOST_REQUIRE_EQUAL( erc.size(), 1u );
    BOOST_CHECK( erc[0].severity == ERC_SEVERITY::INFO );

    auto pushEco = ComputePushEco( sch );
    BOOST_REQUIRE_EQUAL( pushEco.size(), 1u );

    // Simulate concurrent edit to db.kicad_pcb on disk after preview
    ws.WriteFile( "db/db.kicad_pcb",
                  MakeSampleBoardPcb( "J1", 10.0, 10.0, "bottom", { "+3V3", "CONCURRENT_EDIT" } ) );

    // ApplyEcoActions MUST reject the stale push atomically!
    auto res = ApplyEcoActions( sch, pushEco );
    BOOST_CHECK_EQUAL( res.applied_count, 0 );
    BOOST_CHECK_EQUAL( res.errors.size(), 1u );
    BOOST_CHECK( res.errors[0].find( "Stale child board" ) != std::string::npos );
}

BOOST_AUTO_TEST_SUITE_END()
