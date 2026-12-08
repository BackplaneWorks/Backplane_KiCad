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
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/gpl-3.0.html
 */

/**
 * Multi-board design: system schematic format, cross-board ERC, ECO in both directions, connector
 * mating, interference and STEP export, all against the real three-board fixture in
 * qa/data/pcbnew/multiboard (motherboard + bottom-mounted sensor mezzanine + cabled display).
 */

#include <boost/test/unit_test.hpp>

#include <pcbnew_utils/board_file_utils.h>

#include <multiboard/multiboard_assembly.h>
#include <multiboard/multiboard_board.h>
#include <multiboard/multiboard_erc.h>
#include <multiboard/multiboard_model.h>
#include <multiboard/multiboard_render.h>
#include <multiboard/multiboard_reports.h>

#include <board.h>
#include <footprint.h>
#include <pad.h>
#include <reporter.h>

#include <STEPControl_Reader.hxx>
#include <TopExp_Explorer.hxx>

#include <algorithm>
#include <unistd.h>
#include <filesystem>
#include <set>


namespace
{
std::filesystem::path fixtureDir()
{
    return std::filesystem::path( KI_TEST::GetPcbnewTestDataDir() ) / "multiboard";
}


/// A scratch copy of the fixture (child boards are written by the ECO tests).
struct FIXTURE_COPY
{
    std::filesystem::path root;

    FIXTURE_COPY()
    {
        root = std::filesystem::temp_directory_path()
               / ( "kicad-multiboard-qa-" + std::to_string( ::getpid() ) );
        std::filesystem::remove_all( root );
        std::filesystem::copy( fixtureDir(), root, std::filesystem::copy_options::recursive );
    }

    ~FIXTURE_COPY()
    {
        std::error_code ec;
        std::filesystem::remove_all( root, ec );
    }

    std::filesystem::path system() const { return root / "sensor_system.kicad_mbsch"; }
    std::filesystem::path assembly() const { return root / "sensor_system.kicad_mbasm"; }
};


MB_ENTRY entry( const std::string& aRef, std::vector<MB_PIN> aPins )
{
    MB_ENTRY e;
    e.ref = aRef;
    e.footprint = "Connector:Test";
    e.value = aRef;
    e.pins = std::move( aPins );
    return e;
}


/// Two boards joined by one direct connection, A.J1 -> B.J1.
MB_SYSTEM twoBoards( std::vector<MB_PIN> aA, std::vector<MB_PIN> aB,
                     MB_CONNECTION_TYPE aType = MB_CONNECTION_TYPE::DIRECT )
{
    MB_SYSTEM sys;
    sys.name = "Test";
    MB_MODULE a, b;
    a.uuid = MbNewUuid();
    a.name = "A";
    a.project = "a/a.kicad_pro";
    a.entries.push_back( entry( "J1", std::move( aA ) ) );
    b.uuid = MbNewUuid();
    b.name = "B";
    b.project = "b/b.kicad_pro";
    b.entries.push_back( entry( "J1", std::move( aB ) ) );
    sys.modules = { a, b };

    MB_CONNECTION c;
    c.uuid = MbNewUuid();
    c.type = aType;
    c.from_module = "A";
    c.from_entry = "J1";
    c.to_module = "B";
    c.to_entry = "J1";
    sys.connections.push_back( c );
    return sys;
}


bool hasCode( const std::vector<MB_ERC_ITEM>& aItems, MB_ERC_CODE aCode )
{
    return std::any_of( aItems.begin(), aItems.end(),
                        [&]( const MB_ERC_ITEM& i ) { return i.code == aCode; } );
}


/// Live data for every module, read from the real child boards, and the system snapshot imported.
MB_LIVE importAll( MB_SYSTEM& aSystem )
{
    MB_LIVE live = MbLoadLive( aSystem );
    MbApplyImport( aSystem, live, MbPlanImport( aSystem, live ) );
    return live;
}


const PAD* findPad( const BOARD& aBoard, const std::string& aRef, const std::string& aPin )
{
    const FOOTPRINT* fp = aBoard.FindFootprintByReference( wxString::FromUTF8( aRef ) );

    for( const PAD* pad : fp->Pads() )
    {
        if( pad->GetNumber().ToStdString() == aPin )
            return pad;
    }

    return nullptr;
}
} // namespace


BOOST_AUTO_TEST_SUITE( Multiboard )


BOOST_AUTO_TEST_CASE( SystemFormatRoundTrips )
{
    MB_SYSTEM sys = twoBoards( { { "1", "+5V" }, { "2", "GND" }, { "3", "/sheet/TX \"a\"" } },
                               { { "1", "+5V" }, { "2", "GND" }, { "3", "" } },
                               MB_CONNECTION_TYPE::HARNESS );
    sys.modules[0].project = "boards/main board/main board.kicad_pro";
    sys.modules[0].entries[0].bottom = true;
    sys.modules[0].entries[0].x_mm = 12.7;
    sys.modules[0].entries[0].rotation_deg = 180;
    sys.connections[0].harness = "Loom \"A\"";
    sys.connections[0].length_mm = 250;
    sys.connections[0].pins = { { "1", "1" }, { "2", "3" }, { "3", "2" } };

    const std::string text = sys.Format();
    MB_SYSTEM         back = MB_SYSTEM::Parse( text );

    BOOST_CHECK_EQUAL( back.Format(), text );
    BOOST_REQUIRE_EQUAL( back.modules.size(), 2 );
    BOOST_CHECK_EQUAL( back.modules[0].project, "boards/main board/main board.kicad_pro" );
    BOOST_CHECK( back.modules[0].entries[0] == sys.modules[0].entries[0] );
    BOOST_CHECK( back.connections[0].type == MB_CONNECTION_TYPE::HARNESS );
    BOOST_CHECK_EQUAL( back.connections[0].harness, "Loom \"A\"" );
    BOOST_CHECK( back.connections[0].pins == sys.connections[0].pins );

    MB_ASSEMBLY a;
    a.system = "sys.kicad_mbsch";
    a.boards.push_back( { "A", { 1, 2, 3 }, { 0, 90, 0 }, false } );
    a.mates.push_back( { MbNewUuid(), "A", "J1", "B", "J1", 11.5, 1, -2, 90, true } );
    BOOST_CHECK_EQUAL( MB_ASSEMBLY::Parse( a.Format() ).Format(), a.Format() );
}


BOOST_AUTO_TEST_CASE( SystemFormatRejectsBadInput )
{
    BOOST_CHECK_THROW( MB_SYSTEM::Parse( "(kicad_pcb)" ), MULTIBOARD_PARSE_ERROR );
    BOOST_CHECK_THROW( MB_SYSTEM::Parse( "(kicad_mbsch (version 99999999))" ), MULTIBOARD_PARSE_ERROR );
    BOOST_CHECK_THROW( MB_SYSTEM::Parse( "(kicad_mbsch (module (name \"A\")) (module (name \"A\")))" ),
                       MULTIBOARD_PARSE_ERROR );
    BOOST_CHECK_THROW( MB_SYSTEM::Parse( "(kicad_mbsch (connection (type ribbon) (from \"A\" \"J1\") "
                                         "(to \"B\" \"J1\")))" ),
                       MULTIBOARD_PARSE_ERROR );
    BOOST_CHECK_THROW( MB_SYSTEM::Parse( "(kicad_mbsch (module (name \"A\")" ), MULTIBOARD_PARSE_ERROR );
    BOOST_CHECK_THROW( MB_ASSEMBLY::Parse( "(kicad_mbasm (mate (fixed \"A\" \"J1\") (moving \"A\" \"J2\")))" ),
                       MULTIBOARD_PARSE_ERROR );
}


BOOST_AUTO_TEST_CASE( NetPropagationNamesSystemNets )
{
    // A's auto-named net meets B's named net: the system net takes the user name; power wins.
    MB_SYSTEM sys = twoBoards( { { "1", "/VCC_3V3" }, { "2", "Net-(U1-Pad4)" } },
                               { { "1", "+3V3" }, { "2", "/SDA" } } );
    std::vector<MB_SYSTEM_NET> nets = MbPropagateNets( sys );
    BOOST_REQUIRE_EQUAL( nets.size(), 2 );

    std::set<std::string> names;

    for( const MB_SYSTEM_NET& n : nets )
    {
        names.insert( n.name );
        BOOST_CHECK_EQUAL( n.pins.size(), 2 );
    }

    BOOST_CHECK( names.count( "SDA" ) );
    BOOST_CHECK( names.count( "+3V3" ) || names.count( "VCC_3V3" ) );
}


BOOST_AUTO_TEST_CASE( ErcPinCountMismatch )
{
    MB_SYSTEM sys = twoBoards( { { "1", "A" }, { "2", "B" }, { "3", "C" } }, { { "1", "A" }, { "2", "B" } } );
    BOOST_CHECK( hasCode( MbRunErc( sys, nullptr ), MB_ERC_CODE::PIN_COUNT_MISMATCH ) );

    // A wire connection with an explicit partial map is allowed to differ in pin count.
    sys.connections[0].type = MB_CONNECTION_TYPE::WIRE;
    sys.connections[0].pins = { { "1", "1" }, { "2", "2" } };
    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, nullptr );
    BOOST_CHECK( !hasCode( items, MB_ERC_CODE::PIN_COUNT_MISMATCH ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::UNCONNECTED_MATING_PIN ) );  // pin 3 carries C
}


BOOST_AUTO_TEST_CASE( ErcNetNameConflictAndPowerShort )
{
    MB_SYSTEM sys = twoBoards( { { "1", "+5V" }, { "2", "/I2C_SDA" }, { "3", "+3V3" } },
                               { { "1", "GND" }, { "2", "/I2C_SCL" }, { "3", "+5V" } } );
    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, nullptr );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::POWER_GROUND_SHORT ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::NET_NAME_CONFLICT ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::POWER_RAIL_CONFLICT ) );
    BOOST_CHECK( items.front().severity == MB_SEVERITY::ERROR );

    // Same names (hierarchy prefix and leading '+' ignored) are fine.
    MB_SYSTEM ok = twoBoards( { { "1", "/sub/+5V" }, { "2", "GND" } }, { { "1", "5V" }, { "2", "/GND" } } );
    BOOST_CHECK( MbRunErc( ok, nullptr ).empty() );
}


BOOST_AUTO_TEST_CASE( ErcUnconnectedMatingPin )
{
    MB_SYSTEM sys = twoBoards( { { "1", "/EN" }, { "2", "GND" } },
                               { { "1", "unconnected-(J1-Pin_1-Pad1)" }, { "2", "GND" } } );
    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, nullptr );
    BOOST_REQUIRE( hasCode( items, MB_ERC_CODE::UNCONNECTED_MATING_PIN ) );
    BOOST_CHECK_EQUAL( items.front().pin, "1" );
}


BOOST_AUTO_TEST_CASE( ErcReversedPinout )
{
    // B's connector is wired mirror-image: pin 1 <-> pin 4 lines everything up.
    MB_SYSTEM sys = twoBoards( { { "1", "+5V" }, { "2", "/TX" }, { "3", "/RX" }, { "4", "GND" } },
                               { { "1", "GND" }, { "2", "/RX" }, { "3", "/TX" }, { "4", "+5V" } } );
    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, nullptr );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::REVERSED_PINOUT ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::POWER_GROUND_SHORT ) );

    // Fixing it with an explicit reversed map (a crossed cable) clears every finding.
    sys.connections[0].type = MB_CONNECTION_TYPE::CABLE;
    sys.connections[0].pins = { { "1", "4" }, { "2", "3" }, { "3", "2" }, { "4", "1" } };
    BOOST_CHECK( MbRunErc( sys, nullptr ).empty() );
}


BOOST_AUTO_TEST_CASE( ErcStaleAndMissingChild )
{
    MB_SYSTEM sys = twoBoards( { { "1", "A" } }, { { "1", "A" } } );
    MB_LIVE   live;
    live["A"].loaded = true;
    live["A"].entries = { entry( "J1", { { "1", "B" } } ) };   // net changed on the board
    live["B"].loaded = false;
    live["B"].error = "file not found";

    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, &live );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::STALE_CHILD ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::MISSING_CHILD ) );

    sys.connections[0].to_entry = "J9";
    BOOST_CHECK( hasCode( MbRunErc( sys, nullptr ), MB_ERC_CODE::MISSING_ENTRY ) );
}


BOOST_AUTO_TEST_CASE( PinSwapEditsTheMap )
{
    MB_SYSTEM sys = twoBoards( { { "1", "/A" }, { "2", "/B" }, { "3", "/C" } },
                               { { "1", "/A" }, { "2", "/C" }, { "3", "/B" } } );
    BOOST_CHECK( hasCode( MbRunErc( sys, nullptr ), MB_ERC_CODE::NET_NAME_CONFLICT ) );

    MB_CONNECTION& c = sys.connections[0];
    BOOST_REQUIRE( c.SwapToPins( sys.FindEntry( "A", "J1" ), "2", "3" ) );
    BOOST_CHECK( ( c.pins == std::vector<MB_PIN_LINK>{ { "1", "1" }, { "2", "3" }, { "3", "2" } } ) );
    BOOST_CHECK( MbRunErc( sys, nullptr ).empty() );
}


BOOST_AUTO_TEST_CASE( FixtureDiscoversBoardEntries )
{
    MB_SYSTEM sys = MB_SYSTEM::Load( fixtureDir() / "sensor_system.kicad_mbsch" );
    MB_LIVE   live = MbLoadLive( sys );

    BOOST_REQUIRE( live["MAIN"].loaded );
    BOOST_REQUIRE( live["SENSOR"].loaded );
    BOOST_REQUIRE( live["DISPLAY"].loaded );

    // Motherboard: host header, mezzanine socket and the display JST; no IC or capacitor.
    std::vector<std::string> refs;

    for( const MB_ENTRY& e : live["MAIN"].entries )
        refs.push_back( e.ref );

    BOOST_CHECK( ( refs == std::vector<std::string>{ "J1", "J2", "J3" } ) );

    const MB_ENTRY& socket = live["MAIN"].entries[1];
    BOOST_CHECK_EQUAL( socket.PinCount(), 10 );
    BOOST_CHECK_EQUAL( socket.footprint, "Connector_PinSocket_2.54mm:PinSocket_2x05_P2.54mm_Vertical" );
    BOOST_CHECK_EQUAL( socket.FindPin( "3" )->net, "/I2C_SDA" );
    BOOST_CHECK( !socket.bottom );

    const MB_ENTRY& header = live["SENSOR"].entries[0];
    BOOST_CHECK_EQUAL( header.ref, "J1" );
    BOOST_CHECK( header.bottom );
    BOOST_CHECK_EQUAL( header.FindPin( "5" )->net, "Net-(J1-Pin_5)" );
    BOOST_CHECK_CLOSE( live["SENSOR"].thickness_mm, 1.6, 1e-6 );
}


BOOST_AUTO_TEST_CASE( FixtureImportChangesAndErc )
{
    MB_SYSTEM sys = MB_SYSTEM::Load( fixtureDir() / "sensor_system.kicad_mbsch" );
    MB_LIVE   live = MbLoadLive( sys );

    // The shipped snapshot is stale: MAIN J1 was added and J4 removed on the board, the sensor's
    // pin 3 net was renamed and the display connector changed footprint.
    std::vector<MB_ECO_ACTION> plan = MbPlanImport( sys, live );
    auto count = [&]( MB_ECO_KIND aKind )
    {
        return std::count_if( plan.begin(), plan.end(),
                              [&]( const MB_ECO_ACTION& a ) { return a.kind == aKind; } );
    };

    BOOST_CHECK_EQUAL( count( MB_ECO_KIND::ADD_ENTRY ), 1 );
    BOOST_CHECK_EQUAL( count( MB_ECO_KIND::REMOVE_ENTRY ), 1 );
    BOOST_CHECK_EQUAL( count( MB_ECO_KIND::UPDATE_ENTRY ), 2 );
    BOOST_CHECK( hasCode( MbRunErc( sys, &live ), MB_ERC_CODE::STALE_CHILD ) );

    for( const MB_ECO_ACTION& a : plan )
    {
        if( a.kind == MB_ECO_KIND::UPDATE_ENTRY && a.module == "SENSOR" )
        {
            BOOST_CHECK_EQUAL( a.before, "net I2C_SDA" );
            BOOST_CHECK_EQUAL( a.after, "net SDA" );
            BOOST_CHECK( a.affects.find( "MAIN J2 <-> SENSOR J1" ) != std::string::npos );
        }
    }

    // Unchecked actions are skipped.
    plan[0].enabled = false;
    BOOST_CHECK_EQUAL( MbApplyImport( sys, live, plan ), 3 );
    BOOST_CHECK_EQUAL( MbPlanImport( sys, live ).size(), 1 );
    MbApplyImport( sys, live, MbPlanImport( sys, live ) );
    BOOST_CHECK( MbPlanImport( sys, live ).empty() );

    std::vector<MB_ERC_ITEM> items = MbRunErc( sys, &live );
    BOOST_CHECK( !hasCode( items, MB_ERC_CODE::STALE_CHILD ) );
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::NET_NAME_CONFLICT ) );      // I2C_SDA vs SDA
    BOOST_CHECK( hasCode( items, MB_ERC_CODE::UNCONNECTED_MATING_PIN ) ); // SENSOR_EN unconnected
    BOOST_CHECK( !hasCode( items, MB_ERC_CODE::POWER_GROUND_SHORT ) );
    BOOST_CHECK( !hasCode( items, MB_ERC_CODE::PIN_COUNT_MISMATCH ) );

    // The crossed UART cable lines TX up with TX.
    for( const MB_LINK_ROW& row : MbConnectionRows( sys ) )
    {
        if( row.from_module == "MAIN" && row.from_entry == "J3" && row.from_pin == "3" )
        {
            BOOST_CHECK_EQUAL( row.to_pin, "4" );
            BOOST_CHECK( row.status == MB_LINK_STATUS::OK );
            BOOST_CHECK_EQUAL( row.system_net, "UART_TX" );
        }
    }

    // Netlist and BOM exports carry the propagated nets and parts.
    const std::string netlist = MbFormatNetlist( sys );
    BOOST_CHECK( netlist.find( "(name \"SENSOR_INT\")" ) != std::string::npos );
    BOOST_CHECK( MbFormatBomCsv( sys ).find( "PinSocket_2x05" ) != std::string::npos );
}


BOOST_AUTO_TEST_CASE( FixtureUpdateChildBoardsWritesThePcb )
{
    FIXTURE_COPY copy;
    MB_SYSTEM    sys = MB_SYSTEM::Load( copy.system() );
    importAll( sys );

    std::vector<MB_ECO_ACTION> plan = MbPlanUpdateChildren( sys );
    auto rename = std::find_if( plan.begin(), plan.end(),
                                []( const MB_ECO_ACTION& a )
                                { return a.kind == MB_ECO_KIND::RENAME_NET && a.module == "SENSOR"; } );
    BOOST_REQUIRE( rename != plan.end() );
    BOOST_CHECK_EQUAL( rename->before, "Net-(J1-Pin_5)" );
    BOOST_CHECK_EQUAL( rename->after, "SENSOR_INT" );

    auto assign = std::find_if( plan.begin(), plan.end(),
                                []( const MB_ECO_ACTION& a )
                                { return a.kind == MB_ECO_KIND::ASSIGN_NET && a.pin == "7"; } );
    BOOST_REQUIRE( assign != plan.end() );

    // Apply only the rename.
    for( MB_ECO_ACTION& a : plan )
        a.enabled = &a == &*rename;

    BOOST_CHECK_EQUAL( MbApplyUpdateChildren( sys, plan, nullptr ), 1 );

    std::shared_ptr<BOARD> board = MbLoadChildBoard( copy.root / "sensor/sensor.kicad_pcb" );
    BOOST_CHECK( board->FindNet( wxT( "SENSOR_INT" ) ) );
    BOOST_CHECK( !board->FindNet( wxT( "Net-(J1-Pin_5)" ) ) );

    // The sensor IC's pin on the same net moved with it.
    BOOST_CHECK( findPad( *board, "U1", "3" )->GetNetname() == wxT( "SENSOR_INT" ) );
    // The unchecked assignment was not written: pin 7 is still unconnected.
    BOOST_CHECK( findPad( *board, "J1", "7" )->GetNetname().StartsWith( wxT( "unconnected" ) ) );

    // A previous good board is kept beside it.
    BOOST_CHECK( std::filesystem::exists( copy.root / "sensor/sensor.kicad_pcb-bak" ) );

    // Replaying the same (now stale) preview changes nothing: the pad is no longer on the net
    // the preview showed.
    BOOST_CHECK_EQUAL( MbApplyUpdateChildren( sys, plan, nullptr ), 0 );

    // Snapshot was refreshed; the plan now only holds the skipped assignment.
    BOOST_CHECK_EQUAL( sys.FindEntry( "SENSOR", "J1" )->FindPin( "5" )->net, "SENSOR_INT" );
    BOOST_CHECK( MbPlanImport( sys, MbLoadLive( sys ) ).empty() );
}


BOOST_AUTO_TEST_CASE( TransformsDecomposeAndCompose )
{
    const std::array<double, 3> t{ 10, -5, 3 }, r{ 30, -20, 75 };
    const gp_Trsf               trsf = MbPlacementTransform( t, r );
    std::array<double, 3>       t2, r2;
    MbDecomposeTransform( trsf, t2, r2 );

    for( int k = 0; k < 3; ++k )
    {
        BOOST_CHECK_SMALL( t2[k] - t[k], 1e-9 );
        BOOST_CHECK_SMALL( r2[k] - r[k], 1e-9 );
    }
}


BOOST_AUTO_TEST_CASE( FixtureMateAlignsEveryMappedPin )
{
    MB_SYSTEM   sys = MB_SYSTEM::Load( fixtureDir() / "sensor_system.kicad_mbsch" );
    MB_ASSEMBLY asmb = MB_ASSEMBLY::Load( fixtureDir() / "sensor_system.kicad_mbasm" );
    MB_LIVE     live = importAll( sys );

    MB_RESOLVED_ASSEMBLY resolved = MbResolveAssembly( asmb, sys, live );
    BOOST_REQUIRE( resolved.errors.empty() );

    const MB_RESOLVED_BOARD* main = resolved.Find( "MAIN" );
    const MB_RESOLVED_BOARD* sensor = resolved.Find( "SENSOR" );
    BOOST_REQUIRE( main && sensor && sensor->mate );

    std::shared_ptr<BOARD> mainBoard = MbLoadChildBoard( fixtureDir() / "main/main.kicad_pcb" );
    std::shared_ptr<BOARD> sensorBoard = MbLoadChildBoard( fixtureDir() / "sensor/sensor.kicad_pcb" );

    // Every socket pin N on the motherboard sits directly under header pin N of the mezzanine,
    // and the mezzanine's bottom face is exactly one standoff above the motherboard's top face.
    for( int pin = 1; pin <= 10; ++pin )
    {
        const PAD* s = findPad( *mainBoard, "J2", std::to_string( pin ) );
        const PAD* h = findPad( *sensorBoard, "J1", std::to_string( pin ) );
        gp_XYZ     sp( s->GetX() / 1e6, -s->GetY() / 1e6, 1.6 );
        gp_XYZ     hp( h->GetX() / 1e6, -h->GetY() / 1e6, 0.0 );
        main->transform.Transforms( sp );
        sensor->transform.Transforms( hp );

        BOOST_CHECK_SMALL( hp.X() - sp.X(), 1e-6 );
        BOOST_CHECK_SMALL( hp.Y() - sp.Y(), 1e-6 );
        BOOST_CHECK_CLOSE( hp.Z() - sp.Z(), asmb.mates[0].standoff_mm, 1e-6 );
    }

    BOOST_CHECK( MbCheckMatePins( resolved, asmb, sys, live ).empty() );

    // Twisting the mate by 180 degrees about pin 1 breaks the alignment of every other pin.
    asmb.mates[0].rotate_deg = 180;
    MB_RESOLVED_ASSEMBLY twisted = MbResolveAssembly( asmb, sys, live );
    gp_XYZ               p2( findPad( *sensorBoard, "J1", "2" )->GetX() / 1e6,
                             -findPad( *sensorBoard, "J1", "2" )->GetY() / 1e6, 0.0 );
    twisted.Find( "SENSOR" )->transform.Transforms( p2 );
    gp_XYZ s2( findPad( *mainBoard, "J2", "2" )->GetX() / 1e6,
               -findPad( *mainBoard, "J2", "2" )->GetY() / 1e6, 1.6 );
    BOOST_CHECK_GT( std::hypot( p2.X() - s2.X(), p2.Y() - s2.Y() ), 1.0 );

    // ...and the physical mate check reports it as a reversed pinout with the fix.
    std::vector<MB_ERC_ITEM> mateErc = MbCheckMatePins( twisted, asmb, sys, live );
    BOOST_REQUIRE_EQUAL( mateErc.size(), 1 );
    BOOST_CHECK( mateErc[0].code == MB_ERC_CODE::REVERSED_PINOUT );
    BOOST_CHECK( mateErc[0].message.find( "to 0 deg" ) != std::string::npos );

    // A mate cycle is reported, not looped on.
    asmb.mates.push_back( { MbNewUuid(), "SENSOR", "J1", "MAIN", "J2", 5 } );
    BOOST_CHECK( !MbResolveAssembly( asmb, sys, live ).errors.empty() );
}


BOOST_AUTO_TEST_CASE( FixtureInterferenceRenderAndStep )
{
    MB_SYSTEM   sys = MB_SYSTEM::Load( fixtureDir() / "sensor_system.kicad_mbsch" );
    MB_ASSEMBLY asmb = MB_ASSEMBLY::Load( fixtureDir() / "sensor_system.kicad_mbasm" );
    MB_LIVE     live = importAll( sys );

    const std::filesystem::path out = std::filesystem::temp_directory_path()
                                      / ( "kicad-multiboard-step-" + std::to_string( ::getpid() ) );
    std::filesystem::create_directories( out );

    MB_GEOMETRY_CACHE    cache( out / "cache" );
    MB_RESOLVED_ASSEMBLY resolved = MbResolveAssembly( asmb, sys, live );
    auto geometry = [&]( const MB_RESOLVED_BOARD& b ) -> const MB_BOARD_GEOMETRY&
    {
        return cache.Get( b.module, b.pcb );
    };

    // Real component solids came through (3D models resolved via ${KIPRJMOD}).
    const MB_BOARD_GEOMETRY& mainGeom = geometry( *resolved.Find( "MAIN" ) );
    std::set<std::string>    names;

    for( const MB_PART& p : mainGeom.parts )
        names.insert( p.name );

    BOOST_CHECK( names.count( "C10" ) );
    BOOST_CHECK( names.count( "J2" ) );
    BOOST_CHECK_GT( mainGeom.TriangleCount(), 1000 );

    std::vector<MB_INTERFERENCE> hits = MbCheckInterference( resolved, asmb, geometry );

    auto has = [&]( MB_INTERFERENCE_KIND aKind, const std::string& aPartA, const std::string& aBoardB )
    {
        return std::any_of( hits.begin(), hits.end(),
                            [&]( const MB_INTERFERENCE& h )
                            {
                                return h.kind == aKind
                                       && ( ( h.part_a == aPartA && h.board_b == aBoardB )
                                            || ( h.part_b == aPartA && h.board_a == aBoardB ) );
                            } );
    };

    // A fully seated 2.54 mm header/socket stack puts the mezzanine 11.04 mm up; the 12.5 mm tall
    // 1000 uF can under it hits the mezzanine.  The mated connectors engage each other and are
    // reported as MATED, not as a collision.
    BOOST_CHECK( has( MB_INTERFERENCE_KIND::COLLISION, "C10", "SENSOR" ) );
    BOOST_CHECK( has( MB_INTERFERENCE_KIND::MATED, "J2", "SENSOR" ) );
    BOOST_CHECK( !has( MB_INTERFERENCE_KIND::COLLISION, "J2", "SENSOR" ) );

    // Raising the mezzanine clears the collision.
    asmb.mates[0].standoff_mm = 15.0;
    MB_RESOLVED_ASSEMBLY raised = MbResolveAssembly( asmb, sys, live );
    hits = MbCheckInterference( raised, asmb, geometry );
    BOOST_CHECK( !has( MB_INTERFERENCE_KIND::COLLISION, "C10", "SENSOR" ) );

    // Unified STEP: one file, every board inside, readable as solids.
    const std::filesystem::path step = out / "assembly.step";
    BOOST_REQUIRE( MbExportAssemblyStep( resolved, sys.name, step, cache, nullptr ) );

    STEPControl_Reader reader;
    BOOST_REQUIRE( reader.ReadFile( step.string().c_str() ) == IFSelect_RetDone );
    BOOST_REQUIRE( reader.TransferRoots() > 0 );
    int solids = 0;

    for( TopExp_Explorer ex( reader.OneShape(), TopAbs_SOLID ); ex.More(); ex.Next() )
        solids++;

    BOOST_CHECK_GT( solids, 12 );   // 3 board bodies + every component model

    // The renderer draws the scene (not just the background).
    std::vector<MB_RENDER_ITEM> items;

    for( const MB_RESOLVED_BOARD& b : resolved.boards )
    {
        for( const MB_PART& p : geometry( b ).parts )
            items.push_back( { &p, b.transform } );
    }

    MB_CAMERA             camera;
    std::array<double, 3> lo, hi;
    BOOST_REQUIRE( MbItemsBounds( items, lo, hi ) );
    camera.Fit( lo, hi );
    std::vector<uint8_t> rgb = MB_RENDERER().Render( 160, 100, items, {}, camera, 1 );
    const uint8_t        bg[3] = { rgb[0], rgb[1], rgb[2] };
    int                  drawn = 0;

    for( size_t i = 0; i < rgb.size(); i += 3 )
        drawn += std::abs( rgb[i] - bg[0] ) + std::abs( rgb[i + 1] - bg[1] ) > 40;

    BOOST_CHECK_GT( drawn, 1500 );

    std::error_code ec;
    std::filesystem::remove_all( out, ec );
}


BOOST_AUTO_TEST_SUITE_END()
