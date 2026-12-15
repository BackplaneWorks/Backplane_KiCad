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

#include "export_copper_json.h"

#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <base_units.h>
#include <footprint.h>
#include <geometry/shape_poly_set.h>
#include <geometry/shape_segment.h>
#include <macros.h>
#include <netinfo.h>
#include <pad.h>
#include <paths.h>
#include <pcb_barcode.h>
#include <pcb_shape.h>
#include <pcb_text.h>
#include <pcb_textbox.h>
#include <pcb_track.h>
#include "fab_model/fab_stackup.h"
#include <reporter.h>
#include <streamwrapper.h>
#include <string_utils.h>
#include <wx/filename.h>
#include <zone.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <set>

namespace
{

double roundMm( double aVal )
{
    // Round to 1 nm (1e-6 mm) to eliminate floating-point noise while preserving full KiCad IU precision.
    double r = std::round( aVal * 1e6 ) / 1e6;
    return ( r == 0.0 ) ? 0.0 : r;
}


double iuToMm( int aIU )
{
    return roundMm( pcbIUScale.IUTomm( aIU ) );
}


nlohmann::json serializeChain( const SHAPE_LINE_CHAIN& aChain )
{
    nlohmann::json pts = nlohmann::json::array();

    for( int i = 0; i < aChain.PointCount(); ++i )
    {
        const VECTOR2I& pt = aChain.CPoint( i );
        pts.push_back( nlohmann::json::array( { iuToMm( pt.x ), iuToMm( pt.y ) } ) );
    }

    return pts;
}


nlohmann::json serializePolySet( const SHAPE_POLY_SET& aPolySet )
{
    nlohmann::json result = nlohmann::json::array();

    for( int i = 0; i < aPolySet.OutlineCount(); ++i )
    {
        const SHAPE_LINE_CHAIN& outline = aPolySet.COutline( i );

        if( outline.PointCount() < 3 )
            continue;

        nlohmann::json polyObj;
        polyObj["outline"] = serializeChain( outline );

        nlohmann::json holes = nlohmann::json::array();

        for( int h = 0; h < aPolySet.HoleCount( i ); ++h )
        {
            const SHAPE_LINE_CHAIN& hole = aPolySet.CHole( i, h );

            if( hole.PointCount() >= 3 )
                holes.push_back( serializeChain( hole ) );
        }

        polyObj["holes"] = std::move( holes );
        result.push_back( std::move( polyObj ) );
    }

    return result;
}


struct COPPER_LAYER_Z
{
    double zBottomMm = 0.0;
    double zTopMm = 0.0;
    double zCenterMm = 0.0;
    double thicknessMm = 0.0;
};


std::string stackupTypeString( BOARD_STACKUP_ITEM_TYPE aType )
{
    switch( aType )
    {
    case BS_ITEM_TYPE_COPPER: return "copper";
    case BS_ITEM_TYPE_DIELECTRIC: return "dielectric";
    case BS_ITEM_TYPE_SOLDERMASK: return "soldermask";
    case BS_ITEM_TYPE_SILKSCREEN: return "silkscreen";
    case BS_ITEM_TYPE_SOLDERPASTE: return "solderpaste";
    default: return "undefined";
    }
}


std::string viaTypeString( VIATYPE aType )
{
    switch( aType )
    {
    case VIATYPE::THROUGH: return "through";
    case VIATYPE::BLIND: return "blind";
    case VIATYPE::BURIED: return "buried";
    case VIATYPE::MICROVIA: return "micro";
    default: return "through";
    }
}


void addGraphicItemCopper( const BOARD_ITEM* aItem, const LSET& aSelectedCuMask,
                           const std::function<bool( const wxString& )>& aNetMatches,
                           int aMaxErrorIU,
                           std::map<PCB_LAYER_ID, std::map<wxString, SHAPE_POLY_SET>>& aCopperShapes )
{
    PCB_LAYER_ID layer = aItem->GetLayer();

    if( !IsCopperLayer( layer ) || !aSelectedCuMask.Contains( layer ) )
        return;

    switch( aItem->Type() )
    {
    case PCB_SHAPE_T:
    {
        const PCB_SHAPE* shape = static_cast<const PCB_SHAPE*>( aItem );
        const wxString   netName = shape->GetNetname();

        if( !aNetMatches( netName ) )
            return;

        shape->TransformShapeToPolySet( aCopperShapes[layer][netName], layer, 0, aMaxErrorIU,
                                        ERROR_INSIDE );

        if( shape->IsHatchedFill() )
            aCopperShapes[layer][netName].Append( shape->GetHatching() );

        break;
    }

    case PCB_TEXT_T:
    {
        const wxString netName;

        if( !aNetMatches( netName ) )
            return;

        const PCB_TEXT* text = static_cast<const PCB_TEXT*>( aItem );
        text->TransformTextToPolySet( aCopperShapes[layer][netName], 0, aMaxErrorIU, ERROR_INSIDE );
        break;
    }

    case PCB_TEXTBOX_T:
    {
        const wxString netName;

        if( !aNetMatches( netName ) )
            return;

        const PCB_TEXTBOX* textbox = static_cast<const PCB_TEXTBOX*>( aItem );

        if( textbox->IsBorderEnabled() )
        {
            textbox->PCB_SHAPE::TransformShapeToPolygon( aCopperShapes[layer][netName], layer, 0,
                                                         aMaxErrorIU, ERROR_INSIDE );
        }

        textbox->TransformTextToPolySet( aCopperShapes[layer][netName], 0, aMaxErrorIU,
                                         ERROR_INSIDE );
        break;
    }

    case PCB_BARCODE_T:
    {
        const wxString netName;

        if( !aNetMatches( netName ) )
            return;

        const PCB_BARCODE* barcode = static_cast<const PCB_BARCODE*>( aItem );
        barcode->TransformShapeToPolySet( aCopperShapes[layer][netName], layer, 0, aMaxErrorIU,
                                          ERROR_INSIDE );
        break;
    }

    default:
        break;
    }
}

} // namespace


bool ExportCopperJson( BOARD& aBoard, const COPPER_JSON_EXPORT_PARAMS& aParams,
                       nlohmann::json& aOutJson, REPORTER* aReporter )
{
    const double maxErrorMm = std::max( 0.0001, aParams.maxErrorMm );
    const int    maxErrorIU = std::max<int>( 1, pcbIUScale.mmToIU( maxErrorMm ) );

    // 1. Build synchronized stackup snapshot without mutating aBoard, and compute bottom-up Z heights.
    FAB_STACKUP                     fabStackup( aBoard );
    const auto&                     stackupItems = fabStackup.Stackup().GetList();
    std::map<PCB_LAYER_ID, COPPER_LAYER_Z> cuLayerZ;
    std::vector<nlohmann::json>     stackupReverse;
    int64_t                         zCursorIU = 0;

    for( auto it = stackupItems.rbegin(); it != stackupItems.rend(); ++it )
    {
        const BOARD_STACKUP_ITEM* item = *it;

        if( !item || !item->IsEnabled() )
            continue;

        const BOARD_STACKUP_ITEM_TYPE type = item->GetType();

        if( type != BS_ITEM_TYPE_COPPER && type != BS_ITEM_TYPE_DIELECTRIC
            && type != BS_ITEM_TYPE_SOLDERMASK )
        {
            continue;
        }

        const int subCount = std::max( 1, item->GetSublayersCount() );

        // Sublayers in BOARD_STACKUP_ITEM are stored top-to-bottom; iterate in reverse for bottom-up Z.
        for( int sub = subCount - 1; sub >= 0; --sub )
        {
            const int     thickIU = std::max( 0, item->GetThickness( sub ) );
            const int64_t zBotIU = zCursorIU;
            const int64_t zTopIU = zCursorIU + thickIU;
            zCursorIU = zTopIU;

            const double zBotMm = roundMm( pcbIUScale.IUTomm( zBotIU ) );
            const double zTopMm = roundMm( pcbIUScale.IUTomm( zTopIU ) );
            const double zCenterMm = roundMm( 0.5 * ( zBotMm + zTopMm ) );
            const double thickMm = roundMm( pcbIUScale.IUTomm( thickIU ) );

            nlohmann::json entry;
            PCB_LAYER_ID   brdLayer = item->GetBrdLayerId();

            if( brdLayer != UNDEFINED_LAYER )
            {
                entry["name"] = TO_UTF8( aBoard.GetLayerName( brdLayer ) );
                entry["layer_id"] = TO_UTF8( LSET::Name( brdLayer ) );
            }
            else
            {
                wxString dielName = item->FormatDielectricLayerName();

                if( subCount > 1 )
                    dielName += wxString::Format( wxS( " (%d/%d)" ), sub + 1, subCount );

                entry["name"] = TO_UTF8( dielName );
                entry["layer_id"] = nullptr;
            }

            entry["type"] = stackupTypeString( type );
            entry["material"] = TO_UTF8( item->GetMaterial( sub ) );
            entry["thickness_mm"] = thickMm;
            entry["z_bottom_mm"] = zBotMm;
            entry["z_top_mm"] = zTopMm;
            entry["z_center_mm"] = zCenterMm;

            if( item->HasEpsilonRValue() )
                entry["epsilon_r"] = item->GetEpsilonR( sub );

            if( item->HasLossTangentValue() )
                entry["loss_tangent"] = item->GetLossTangent( sub );

            if( type == BS_ITEM_TYPE_COPPER && IsCopperLayer( brdLayer ) )
            {
                cuLayerZ[brdLayer] = COPPER_LAYER_Z{ zBotMm, zTopMm, zCenterMm, thickMm };
            }

            stackupReverse.push_back( std::move( entry ) );
        }
    }

    nlohmann::json stackupJson = nlohmann::json::array();

    for( auto it = stackupReverse.rbegin(); it != stackupReverse.rend(); ++it )
        stackupJson.push_back( std::move( *it ) );

    double boardThicknessMm =
            ( zCursorIU > 0 ) ? roundMm( pcbIUScale.IUTomm( zCursorIU ) )
                              : iuToMm( aBoard.GetDesignSettings().GetBoardThickness() );

    // 2. Resolve copper layers to export.
    LSEQ selectedLayers;
    LSET enabledCu = aBoard.GetEnabledLayers() & LSET::AllCuMask();

    if( aParams.layers.empty() )
    {
        selectedLayers = enabledCu.SeqStackupForPlotting();
    }
    else
    {
        std::set<PCB_LAYER_ID> seen;

        for( PCB_LAYER_ID layer : aParams.layers )
        {
            if( IsCopperLayer( layer ) && enabledCu.Contains( layer ) && seen.insert( layer ).second )
                selectedLayers.push_back( layer );
        }
    }

    LSET selectedCuMask;

    for( PCB_LAYER_ID layer : selectedLayers )
        selectedCuMask.set( layer );

    // 3. Net filter & net code table.
    std::set<wxString> netFilter( aParams.nets.begin(), aParams.nets.end() );

    auto netMatches = [&]( const wxString& aNetName ) -> bool
    {
        return netFilter.empty() || netFilter.count( aNetName ) > 0;
    };

    std::map<wxString, int> netCodes;

    for( const NETINFO_ITEM* net : aBoard.GetNetInfo() )
    {
        if( net )
            netCodes[net->GetNetname()] = net->GetNetCode();
    }

    auto getNetCode = [&]( const wxString& aNetName ) -> int
    {
        auto it = netCodes.find( aNetName );
        return ( it != netCodes.end() ) ? it->second : 0;
    };

    // 4. Board outline & bounding box.
    SHAPE_POLY_SET boardOutline;
    nlohmann::json boardOutlineJson = nlohmann::json::array();
    nlohmann::json boardBboxJson = nullptr;

    if( aBoard.GetBoardPolygonOutlines( boardOutline, false ) && !boardOutline.IsEmpty() )
    {
        boardOutline.Unfracture();
        boardOutlineJson = serializePolySet( boardOutline );
        BOX2I bb = boardOutline.BBox();
        boardBboxJson = {
            { "min_x", iuToMm( bb.GetLeft() ) },
            { "min_y", iuToMm( bb.GetTop() ) },
            { "max_x", iuToMm( bb.GetRight() ) },
            { "max_y", iuToMm( bb.GetBottom() ) },
        };
    }
    else
    {
        BOX2I bb = aBoard.GetBoardEdgesBoundingBox();

        if( bb.GetWidth() == 0 && bb.GetHeight() == 0 )
            bb = aBoard.ComputeBoundingBox();

        if( bb.GetWidth() > 0 || bb.GetHeight() > 0 )
        {
            boardBboxJson = {
                { "min_x", iuToMm( bb.GetLeft() ) },
                { "min_y", iuToMm( bb.GetTop() ) },
                { "max_x", iuToMm( bb.GetRight() ) },
                { "max_y", iuToMm( bb.GetBottom() ) },
            };
        }
    }

    // 5. Collect copper geometry per (layer, net) and drill holes per layer, plus via barrels.
    std::map<PCB_LAYER_ID, std::map<wxString, SHAPE_POLY_SET>> copperShapes;
    std::map<PCB_LAYER_ID, SHAPE_POLY_SET>                     layerHoles;
    nlohmann::json                                             viasJson = nlohmann::json::array();

    // Tracks and vias.
    for( const PCB_TRACK* track : aBoard.Tracks() )
    {
        if( !track )
            continue;

        if( track->Type() == PCB_VIA_T )
        {
            const PCB_VIA* via = static_cast<const PCB_VIA*>( track );
            LSET           viaLayers = via->GetLayerSet() & selectedCuMask;

            if( viaLayers.none() )
                continue;

            if( via->GetDrillValue() > 0 )
            {
                std::shared_ptr<SHAPE_SEGMENT> holeShape = via->GetEffectiveHoleShape();

                if( holeShape )
                {
                    SHAPE_POLY_SET holePoly;
                    holeShape->TransformToPolygon( holePoly, maxErrorIU, ERROR_INSIDE );

                    for( PCB_LAYER_ID layer : viaLayers )
                        layerHoles[layer].Append( holePoly );
                }
            }

            const wxString netName = via->GetNetname();

            if( !netMatches( netName ) )
                continue;

            for( PCB_LAYER_ID layer : viaLayers )
            {
                std::shared_ptr<SHAPE> shape = via->GetEffectiveShape( layer );

                if( shape )
                    shape->TransformToPolygon( copperShapes[layer][netName], maxErrorIU,
                                               ERROR_INSIDE );
            }

            PCB_LAYER_ID topLayer = F_Cu;
            PCB_LAYER_ID botLayer = B_Cu;
            via->LayerPair( &topLayer, &botLayer );

            double zStartMm = cuLayerZ.count( topLayer ) ? cuLayerZ[topLayer].zTopMm : boardThicknessMm;
            double zEndMm = cuLayerZ.count( botLayer ) ? cuLayerZ[botLayer].zBottomMm : 0.0;

            nlohmann::json viaObj;
            viaObj["net"] = TO_UTF8( netName );
            viaObj["net_code"] = getNetCode( netName );
            viaObj["x_mm"] = iuToMm( via->GetPosition().x );
            viaObj["y_mm"] = iuToMm( via->GetPosition().y );
            viaObj["diameter_mm"] = iuToMm( via->GetWidth( topLayer ) );
            viaObj["drill_mm"] = iuToMm( via->GetDrillValue() );
            viaObj["start_layer"] = TO_UTF8( LSET::Name( topLayer ) );
            viaObj["end_layer"] = TO_UTF8( LSET::Name( botLayer ) );
            viaObj["z_start_mm"] = zStartMm;
            viaObj["z_end_mm"] = zEndMm;
            viaObj["via_type"] = viaTypeString( via->GetViaType() );
            viasJson.push_back( std::move( viaObj ) );
        }
        else
        {
            PCB_LAYER_ID layer = track->GetLayer();

            if( !selectedCuMask.Contains( layer ) )
                continue;

            const wxString netName = track->GetNetname();

            if( !netMatches( netName ) )
                continue;

            track->TransformShapeToPolygon( copperShapes[layer][netName], layer, 0, maxErrorIU,
                                            ERROR_INSIDE );
        }
    }

    // Footprints: pads and copper graphics.
    for( const FOOTPRINT* fp : aBoard.Footprints() )
    {
        if( !fp )
            continue;

        for( const PAD* pad : fp->Pads() )
        {
            if( !pad )
                continue;

            LSET padCuLayers = pad->GetLayerSet() & selectedCuMask;

            if( pad->HasHole() )
            {
                std::shared_ptr<SHAPE_SEGMENT> holeShape = pad->GetEffectiveHoleShape();

                if( holeShape )
                {
                    SHAPE_POLY_SET holePoly;
                    holeShape->TransformToPolygon( holePoly, maxErrorIU, ERROR_INSIDE );
                    LSET holeLayers = ( pad->GetAttribute() == PAD_ATTRIB::NPTH ) ? selectedCuMask
                                                                                  : padCuLayers;

                    for( PCB_LAYER_ID layer : holeLayers )
                        layerHoles[layer].Append( holePoly );
                }
            }

            if( padCuLayers.none() || pad->GetAttribute() == PAD_ATTRIB::NPTH )
                continue;

            const wxString netName = pad->GetNetname();

            if( !netMatches( netName ) )
                continue;

            for( PCB_LAYER_ID layer : padCuLayers )
            {
                pad->TransformShapeToPolygon( copperShapes[layer][netName], layer, 0, maxErrorIU,
                                              ERROR_INSIDE );
            }
        }

        for( const BOARD_ITEM* item : fp->GraphicalItems() )
        {
            if( item )
                addGraphicItemCopper( item, selectedCuMask, netMatches, maxErrorIU, copperShapes );
        }
    }

    // Copper zones (skip keepouts / rule areas).
    for( const ZONE* zone : aBoard.Zones() )
    {
        if( !zone || zone->GetIsRuleArea() )
            continue;

        const wxString netName = zone->GetNetname();

        if( !netMatches( netName ) )
            continue;

        LSET zoneCuLayers = zone->GetLayerSet() & selectedCuMask;

        for( PCB_LAYER_ID layer : zoneCuLayers )
        {
            SHAPE_POLY_SET fillShape;
            zone->TransformSolidAreasShapesToPolygon( layer, fillShape );

            if( !fillShape.IsEmpty() )
            {
                fillShape.Unfracture();
                copperShapes[layer][netName].Append( fillShape );
            }
        }
    }

    // Board-level copper graphics / text.
    for( const BOARD_ITEM* item : aBoard.Drawings() )
    {
        if( item )
            addGraphicItemCopper( item, selectedCuMask, netMatches, maxErrorIU, copperShapes );
    }

    // 6. Simplify/merge per (layer, net), subtract drill holes, and serialize.
    nlohmann::json layersJson = nlohmann::json::array();

    for( PCB_LAYER_ID layer : selectedLayers )
    {
        nlohmann::json layerObj;
        layerObj["name"] = TO_UTF8( aBoard.GetLayerName( layer ) );
        layerObj["canonical_name"] = TO_UTF8( LSET::Name( layer ) );

        auto zIt = cuLayerZ.find( layer );

        if( zIt != cuLayerZ.end() )
        {
            layerObj["thickness_mm"] = zIt->second.thicknessMm;
            layerObj["z_bottom_mm"] = zIt->second.zBottomMm;
            layerObj["z_top_mm"] = zIt->second.zTopMm;
            layerObj["z_center_mm"] = zIt->second.zCenterMm;
        }
        else
        {
            layerObj["thickness_mm"] = 0.0;
            layerObj["z_bottom_mm"] = 0.0;
            layerObj["z_top_mm"] = 0.0;
            layerObj["z_center_mm"] = 0.0;
        }

        SHAPE_POLY_SET holes;
        auto           holesIt = layerHoles.find( layer );

        if( aParams.mergePolygons && holesIt != layerHoles.end() && !holesIt->second.IsEmpty() )
        {
            holes = holesIt->second;
            holes.Simplify();
        }

        nlohmann::json netsJson = nlohmann::json::array();
        auto           layerShapesIt = copperShapes.find( layer );

        if( layerShapesIt != copperShapes.end() )
        {
            for( auto& [netName, polySet] : layerShapesIt->second )
            {
                if( polySet.IsEmpty() )
                    continue;

                if( aParams.mergePolygons )
                {
                    polySet.Simplify();

                    if( !holes.IsEmpty() )
                        polySet.BooleanSubtract( holes );

                    polySet.Unfracture();
                }

                nlohmann::json polygons = serializePolySet( polySet );

                if( polygons.empty() )
                    continue;

                nlohmann::json netObj;
                netObj["net"] = TO_UTF8( netName );
                netObj["net_code"] = getNetCode( netName );
                netObj["polygons"] = std::move( polygons );
                netsJson.push_back( std::move( netObj ) );
            }
        }

        layerObj["nets"] = std::move( netsJson );
        layersJson.push_back( std::move( layerObj ) );
    }

    // 7. Assemble final JSON document.
    nlohmann::json filterLayersJson = nlohmann::json::array();

    for( PCB_LAYER_ID layer : selectedLayers )
        filterLayersJson.push_back( TO_UTF8( LSET::Name( layer ) ) );

    nlohmann::json filterNetsJson = nlohmann::json::array();

    for( const wxString& net : aParams.nets )
        filterNetsJson.push_back( TO_UTF8( net ) );

    wxFileName boardFn( aBoard.GetFileName() );

    aOutJson = {
        { "schema_version", 1 },
        { "units", "mm" },
        { "coord_system", "kicad_pcb" },
        { "board_file", TO_UTF8( boardFn.GetFullName() ) },
        { "board_thickness_mm", boardThicknessMm },
        { "board_bbox_mm", std::move( boardBboxJson ) },
        { "board_outline", std::move( boardOutlineJson ) },
        { "stackup", std::move( stackupJson ) },
        { "filters",
          {
                  { "layers", std::move( filterLayersJson ) },
                  { "nets", std::move( filterNetsJson ) },
                  { "merged", aParams.mergePolygons },
                  { "max_error_mm", maxErrorMm },
          } },
        { "layers", std::move( layersJson ) },
        { "vias", std::move( viasJson ) },
    };

    return true;
}


bool ExportCopperJsonToFile( BOARD& aBoard, const COPPER_JSON_EXPORT_PARAMS& aParams,
                             const wxString& aOutputPath, REPORTER* aReporter )
{
    nlohmann::json doc;

    if( !ExportCopperJson( aBoard, aParams, doc, aReporter ) )
        return false;

    if( !PATHS::EnsurePathExists( aOutputPath, true ) )
    {
        if( aReporter )
            aReporter->Report( _( "Failed to create output directory\n" ), RPT_SEVERITY_ERROR );

        return false;
    }

    OPEN_OSTREAM( outFile, TO_UTF8( aOutputPath ) );

    if( !outFile )
    {
        if( aReporter )
        {
            aReporter->Report( wxString::Format( _( "Failed to create file '%s'.\n" ), aOutputPath ),
                               RPT_SEVERITY_ERROR );
        }

        return false;
    }

    outFile << doc.dump( 2 ) << '\n';
    const bool writeOk = static_cast<bool>( outFile );
    CLOSE_STREAM( outFile );

    if( !writeOk )
    {
        if( aReporter )
        {
            aReporter->Report( wxString::Format( _( "Error writing file '%s'.\n" ), aOutputPath ),
                               RPT_SEVERITY_ERROR );
        }

        return false;
    }

    return true;
}
