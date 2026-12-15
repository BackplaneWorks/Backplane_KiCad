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

#include <qa_utils/wx_utils/unit_test_utils.h>
#include <qa_utils/file_utils.h>

#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <base_units.h>
#include <footprint.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_shape.h>
#include <pcb_track.h>
#include <pcbnew/exporters/export_copper_json.h>
#include <zone.h>
#include <zone_filler.h>

#include <cmath>
#include <fstream>
#include <memory>

namespace
{

std::unique_ptr<BOARD> makeFourLayerTestBoard()
{
    auto board = std::make_unique<BOARD>();
    board->SetFileName( wxT( "test_power_stage.kicad_pcb" ) );

    BOARD_DESIGN_SETTINGS& bds = board->GetDesignSettings();
    board->SetCopperLayerCount( 4 );
    bds.GetStackupDescriptor().SynchronizeWithBoard( &bds );

    // Configure deterministic 4-layer stackup thicknesses & dielectric properties.
    for( BOARD_STACKUP_ITEM* item : bds.GetStackupDescriptor().GetList() )
    {
        if( !item || !item->IsEnabled() )
            continue;

        if( item->GetType() == BS_ITEM_TYPE_SOLDERMASK )
        {
            item->SetThickness( pcbIUScale.mmToIU( 0.01 ) );
            item->SetEpsilonR( 3.8 );
            item->SetLossTangent( 0.02 );
        }
        else if( item->GetType() == BS_ITEM_TYPE_COPPER )
        {
            item->SetThickness( pcbIUScale.mmToIU( 0.035 ) );
        }
        else if( item->GetType() == BS_ITEM_TYPE_DIELECTRIC )
        {
            item->SetThickness( pcbIUScale.mmToIU( 0.2 ) );
            item->SetEpsilonR( 4.4 );
            item->SetLossTangent( 0.018 );
            item->SetMaterial( wxT( "FR4" ) );
        }
    }

    // Add nets: SW1 (1), GND (2), VIN (3).
    auto* netSw1 = new NETINFO_ITEM( board.get(), wxT( "SW1" ), 1 );
    auto* netGnd = new NETINFO_ITEM( board.get(), wxT( "GND" ), 2 );
    auto* netVin = new NETINFO_ITEM( board.get(), wxT( "VIN" ), 3 );
    board->Add( netSw1 );
    board->Add( netGnd );
    board->Add( netVin );

    // Add 40mm x 20mm Edge.Cuts rectangle from (100, 50) to (140, 70).
    auto* outline = new PCB_SHAPE( board.get(), SHAPE_T::RECTANGLE );
    outline->SetLayer( Edge_Cuts );
    outline->SetStart( VECTOR2I( pcbIUScale.mmToIU( 100.0 ), pcbIUScale.mmToIU( 50.0 ) ) );
    outline->SetEnd( VECTOR2I( pcbIUScale.mmToIU( 140.0 ), pcbIUScale.mmToIU( 70.0 ) ) );
    outline->SetWidth( pcbIUScale.mmToIU( 0.1 ) );
    board->Add( outline );

    // Two overlapping tracks on F.Cu net SW1 (should merge to 1 polygon when mergePolygons=true).
    auto* tr1 = new PCB_TRACK( board.get() );
    tr1->SetLayer( F_Cu );
    tr1->SetStart( VECTOR2I( pcbIUScale.mmToIU( 105.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    tr1->SetEnd( VECTOR2I( pcbIUScale.mmToIU( 120.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    tr1->SetWidth( pcbIUScale.mmToIU( 2.0 ) );
    tr1->SetNet( netSw1 );
    board->Add( tr1 );

    auto* tr2 = new PCB_TRACK( board.get() );
    tr2->SetLayer( F_Cu );
    tr2->SetStart( VECTOR2I( pcbIUScale.mmToIU( 118.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    tr2->SetEnd( VECTOR2I( pcbIUScale.mmToIU( 118.0 ), pcbIUScale.mmToIU( 66.0 ) ) );
    tr2->SetWidth( pcbIUScale.mmToIU( 2.0 ) );
    tr2->SetNet( netSw1 );
    board->Add( tr2 );

    // Separate track on B.Cu net VIN.
    auto* trVin = new PCB_TRACK( board.get() );
    trVin->SetLayer( B_Cu );
    trVin->SetStart( VECTOR2I( pcbIUScale.mmToIU( 105.0 ), pcbIUScale.mmToIU( 54.0 ) ) );
    trVin->SetEnd( VECTOR2I( pcbIUScale.mmToIU( 130.0 ), pcbIUScale.mmToIU( 54.0 ) ) );
    trVin->SetWidth( pcbIUScale.mmToIU( 1.5 ) );
    trVin->SetNet( netVin );
    board->Add( trVin );

    // Through-hole via on SW1 at (110, 60).
    auto* via = new PCB_VIA( board.get() );
    via->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 110.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    via->SetWidth( F_Cu, pcbIUScale.mmToIU( 0.8 ) );
    via->SetDrill( pcbIUScale.mmToIU( 0.4 ) );
    via->SetLayerPair( F_Cu, B_Cu );
    via->SetViaType( VIATYPE::THROUGH );
    via->SetNet( netSw1 );
    board->Add( via );

    // Footprint with an SMD pad on F.Cu (SW1) and a PTH pad (GND).
    auto* fp = new FOOTPRINT( board.get() );
    fp->SetReference( wxT( "J1" ) );
    fp->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 125.0 ), pcbIUScale.mmToIU( 60.0 ) ) );

    auto* smdPad = new PAD( fp );
    smdPad->SetNumber( wxT( "1" ) );
    smdPad->SetAttribute( PAD_ATTRIB::SMD );
    smdPad->SetLayerSet( PAD::SMDMask() );
    smdPad->SetShape( F_Cu, PAD_SHAPE::RECTANGLE );
    smdPad->SetSize( F_Cu, VECTOR2I( pcbIUScale.mmToIU( 2.0 ), pcbIUScale.mmToIU( 3.0 ) ) );
    smdPad->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 125.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    smdPad->SetNet( netSw1 );
    fp->Add( smdPad );

    auto* pthPad = new PAD( fp );
    pthPad->SetNumber( wxT( "2" ) );
    pthPad->SetAttribute( PAD_ATTRIB::PTH );
    pthPad->SetLayerSet( PAD::PTHMask() );
    pthPad->SetShape( F_Cu, PAD_SHAPE::CIRCLE );
    pthPad->SetSize( F_Cu, VECTOR2I( pcbIUScale.mmToIU( 2.4 ), pcbIUScale.mmToIU( 2.4 ) ) );
    pthPad->SetDrillSize( VECTOR2I( pcbIUScale.mmToIU( 1.0 ), pcbIUScale.mmToIU( 1.0 ) ) );
    pthPad->SetPosition( VECTOR2I( pcbIUScale.mmToIU( 132.0 ), pcbIUScale.mmToIU( 60.0 ) ) );
    pthPad->SetNet( netGnd );
    fp->Add( pthPad );

    board->Add( fp );

    // Filled copper zone on In1.Cu net GND.
    auto* zone = new ZONE( board.get() );
    zone->SetLayer( In1_Cu );
    zone->SetNet( netGnd );
    zone->SetLocalClearance( pcbIUScale.mmToIU( 0.2 ) );
    zone->Outline()->NewOutline();
    zone->Outline()->Append( pcbIUScale.mmToIU( 102.0 ), pcbIUScale.mmToIU( 52.0 ) );
    zone->Outline()->Append( pcbIUScale.mmToIU( 138.0 ), pcbIUScale.mmToIU( 52.0 ) );
    zone->Outline()->Append( pcbIUScale.mmToIU( 138.0 ), pcbIUScale.mmToIU( 68.0 ) );
    zone->Outline()->Append( pcbIUScale.mmToIU( 102.0 ), pcbIUScale.mmToIU( 68.0 ) );
    board->Add( zone );

    ZONE_FILLER filler( board.get(), nullptr );
    filler.Fill( board->Zones() );

    return board;
}

} // namespace


BOOST_AUTO_TEST_SUITE( ExportCopperJsonSuite )


BOOST_AUTO_TEST_CASE( StackupZHeightsAndBoardOutline )
{
    auto                      board = makeFourLayerTestBoard();
    COPPER_JSON_EXPORT_PARAMS params;
    nlohmann::json            doc;

    BOOST_REQUIRE( ExportCopperJson( *board, params, doc ) );
    BOOST_CHECK_EQUAL( doc.at( "schema_version" ).get<int>(), 1 );
    BOOST_CHECK_EQUAL( doc.at( "units" ).get<std::string>(), "mm" );

    // 4 copper (4 * 0.035 = 0.14) + 3 dielectric (3 * 0.2 = 0.60) + 2 soldermask (2 * 0.01 = 0.02) = 0.76 mm
    const double totalThickness = doc.at( "board_thickness_mm" ).get<double>();
    BOOST_CHECK_CLOSE( totalThickness, 0.76, 1e-3 );

    const auto& stackup = doc.at( "stackup" );
    BOOST_REQUIRE( stackup.is_array() );
    BOOST_REQUIRE_GE( stackup.size(), 9u );

    // Verify top-to-bottom contiguous Z coordinates from totalThickness down to 0.0.
    double expectedTop = totalThickness;

    for( const auto& entry : stackup )
    {
        const double zTop = entry.at( "z_top_mm" ).get<double>();
        const double zBot = entry.at( "z_bottom_mm" ).get<double>();
        const double thick = entry.at( "thickness_mm" ).get<double>();

        BOOST_CHECK_SMALL( zTop - expectedTop, 1e-5 );
        BOOST_CHECK_SMALL( ( zTop - zBot ) - thick, 1e-5 );
        expectedTop = zBot;
    }

    BOOST_CHECK_SMALL( expectedTop, 1e-5 );

    // Verify board outline and bbox.
    BOOST_REQUIRE_EQUAL( doc.at( "board_outline" ).size(), 1u );
    const auto& bbox = doc.at( "board_bbox_mm" );
    BOOST_CHECK_CLOSE( bbox.at( "min_x" ).get<double>(), 100.0, 1e-3 );
    BOOST_CHECK_CLOSE( bbox.at( "min_y" ).get<double>(), 50.0, 1e-3 );
    BOOST_CHECK_CLOSE( bbox.at( "max_x" ).get<double>(), 140.0, 1e-3 );
    BOOST_CHECK_CLOSE( bbox.at( "max_y" ).get<double>(), 70.0, 1e-3 );
}


BOOST_AUTO_TEST_CASE( MergePolygonsDrillHolesAndVias )
{
    auto                      board = makeFourLayerTestBoard();
    COPPER_JSON_EXPORT_PARAMS params;
    params.mergePolygons = true;

    nlohmann::json mergedDoc;
    BOOST_REQUIRE( ExportCopperJson( *board, params, mergedDoc ) );

    // Find F.Cu -> SW1: tr1 + tr2 + via pad overlap into 1 polygon (with 1 via hole),
    // while smdPad at x=125 is separate -> 2 polygons total for SW1 on F.Cu.
    const auto& layers = mergedDoc.at( "layers" );
    BOOST_REQUIRE_EQUAL( layers.size(), 4u );

    bool foundFCuSw1 = false;
    bool foundFCuGnd = false;
    bool foundIn1Gnd = false;

    for( const auto& layer : layers )
    {
        const std::string cname = layer.at( "canonical_name" ).get<std::string>();

        if( cname == "F.Cu" )
        {
            for( const auto& netObj : layer.at( "nets" ) )
            {
                const std::string net = netObj.at( "net" ).get<std::string>();

                if( net == "SW1" )
                {
                    foundFCuSw1 = true;
                    BOOST_CHECK_EQUAL( netObj.at( "polygons" ).size(), 2u );

                    // One of the polygons contains the via drill hole.
                    size_t totalHoles = 0;

                    for( const auto& poly : netObj.at( "polygons" ) )
                        totalHoles += poly.at( "holes" ).size();

                    BOOST_CHECK_EQUAL( totalHoles, 1u );
                }
                else if( net == "GND" )
                {
                    foundFCuGnd = true;
                    // PTH pad has 1 drill hole subtracted.
                    BOOST_REQUIRE_EQUAL( netObj.at( "polygons" ).size(), 1u );
                    BOOST_CHECK_EQUAL( netObj.at( "polygons" )[0].at( "holes" ).size(), 1u );
                }
            }
        }
        else if( cname == "In1.Cu" )
        {
            for( const auto& netObj : layer.at( "nets" ) )
            {
                if( netObj.at( "net" ).get<std::string>() == "GND" )
                {
                    foundIn1Gnd = true;
                    BOOST_CHECK_GE( netObj.at( "polygons" ).size(), 1u );
                }
            }
        }
    }

    BOOST_CHECK( foundFCuSw1 );
    BOOST_CHECK( foundFCuGnd );
    BOOST_CHECK( foundIn1Gnd );

    // Verify via barrel entry and Z span (F.Cu top to B.Cu bottom).
    const auto& vias = mergedDoc.at( "vias" );
    BOOST_REQUIRE_EQUAL( vias.size(), 1u );
    BOOST_CHECK_EQUAL( vias[0].at( "net" ).get<std::string>(), "SW1" );
    BOOST_CHECK_EQUAL( vias[0].at( "start_layer" ).get<std::string>(), "F.Cu" );
    BOOST_CHECK_EQUAL( vias[0].at( "end_layer" ).get<std::string>(), "B.Cu" );
    BOOST_CHECK_EQUAL( vias[0].at( "via_type" ).get<std::string>(), "through" );
    BOOST_CHECK_CLOSE( vias[0].at( "z_start_mm" ).get<double>(), 0.75, 1e-3 );
    BOOST_CHECK_CLOSE( vias[0].at( "z_end_mm" ).get<double>(), 0.01, 1e-3 );

    // Unmerged mode keeps tr1, tr2, via, and smdPad as 4 separate polygons on F.Cu SW1.
    params.mergePolygons = false;
    nlohmann::json unmergedDoc;
    BOOST_REQUIRE( ExportCopperJson( *board, params, unmergedDoc ) );

    for( const auto& layer : unmergedDoc.at( "layers" ) )
    {
        if( layer.at( "canonical_name" ).get<std::string>() == "F.Cu" )
        {
            for( const auto& netObj : layer.at( "nets" ) )
            {
                if( netObj.at( "net" ).get<std::string>() == "SW1" )
                    BOOST_CHECK_EQUAL( netObj.at( "polygons" ).size(), 4u );
            }
        }
    }
}


BOOST_AUTO_TEST_CASE( FilterByNetsAndLayersAndWriteFile )
{
    auto                      board = makeFourLayerTestBoard();
    COPPER_JSON_EXPORT_PARAMS params;
    params.layers = { F_Cu };
    params.nets = { wxT( "SW1" ) };

    KI_TEST::SCOPED_TEMP_DIR tmpDir( "kicad_qa_copper_json", "" );
    const wxString           outPath = wxString::FromUTF8( ( tmpDir.Path() / "copper.json" ).string() );

    BOOST_REQUIRE( ExportCopperJsonToFile( *board, params, outPath ) );

    std::ifstream ifs( outPath.ToStdString() );
    BOOST_REQUIRE( ifs.is_open() );

    nlohmann::json doc = nlohmann::json::parse( ifs );
    BOOST_REQUIRE_EQUAL( doc.at( "layers" ).size(), 1u );
    BOOST_CHECK_EQUAL( doc.at( "layers" )[0].at( "canonical_name" ).get<std::string>(), "F.Cu" );
    BOOST_REQUIRE_EQUAL( doc.at( "layers" )[0].at( "nets" ).size(), 1u );
    BOOST_CHECK_EQUAL( doc.at( "layers" )[0].at( "nets" )[0].at( "net" ).get<std::string>(), "SW1" );
    BOOST_REQUIRE_EQUAL( doc.at( "vias" ).size(), 1u );
    BOOST_CHECK_EQUAL( doc.at( "vias" )[0].at( "net" ).get<std::string>(), "SW1" );
}


BOOST_AUTO_TEST_SUITE_END()
