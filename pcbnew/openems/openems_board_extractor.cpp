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

#include "openems_board_extractor.h"

#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <footprint.h>
#include <geometry/shape_poly_set.h>
#include <lset.h>
#include <pad.h>
#include <pcb_track.h>
#include <zone.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <set>

namespace OPENEMS
{

static constexpr double kSpeedOfLightMmGHz = 299.792458; // c in mm * GHz (since 1 m*Hz = 1e-6 mm*GHz? 3e8 m/s = 3e11 mm/s = 300 mm * GHz)

static inline double IuToMm( int aIu )
{
    return pcbIUScale.IUTomm( aIu );
}

static inline double BoardYToEmMm( int aIuY )
{
    // KiCad PCB canvas has +Y downward; flip to standard right-handed Cartesian (+Y upward)
    return -IuToMm( aIuY );
}

const STACKUP_LAYER* BOARD_EM_MODEL::FindCopperLayer( PCB_LAYER_ID aLayer ) const
{
    for( const STACKUP_LAYER& l : stackup )
    {
        if( l.kind == STACKUP_LAYER::KIND::COPPER && l.layerId == aLayer )
            return &l;
    }

    return nullptr;
}


double BOARD_EM_MODEL::GetCopperLayerZMidMm( PCB_LAYER_ID aLayer ) const
{
    if( const STACKUP_LAYER* l = FindCopperLayer( aLayer ) )
        return 0.5 * ( l->zBottomMm + l->zTopMm );

    if( aLayer == B_Cu )
        return zMinMm;

    return zMaxMm;
}


static void ExtractStackup( const BOARD* aBoard, BOARD_EM_MODEL& aModel )
{
    aModel.stackup.clear();

    const BOARD_DESIGN_SETTINGS& ds = aBoard->GetDesignSettings();
    const BOARD_STACKUP&         bs = ds.GetStackupDescriptor();

    // KiCad's BOARD_STACKUP stores layers top-to-bottom (F.SilkS -> F.Mask -> F.Cu -> dielectric -> ... -> B.Cu -> B.Mask).
    // Extract enabled copper and dielectric layers in top-to-bottom order, then reverse so z=0 sits at B.Cu bottom.
    std::vector<STACKUP_LAYER> topToBottom;

    for( const BOARD_STACKUP_ITEM* item : bs.GetList() )
    {
        if( !item || !item->IsEnabled() )
            continue;

        BOARD_STACKUP_ITEM_TYPE type = item->GetType();

        if( type == BS_ITEM_TYPE_COPPER )
        {
            STACKUP_LAYER sl;
            sl.kind        = STACKUP_LAYER::KIND::COPPER;
            sl.layerId     = item->GetBrdLayerId();
            sl.name        = item->GetLayerName().ToStdString();
            if( sl.name.empty() && sl.layerId != UNDEFINED_LAYER )
                sl.name = LSET::Name( sl.layerId ).ToStdString();
            sl.material    = "Copper";
            sl.thicknessMm = std::max( 0.009, IuToMm( item->GetThickness() ) );
            sl.epsilonR    = 1.0;
            sl.lossTangent = 0.0;
            topToBottom.push_back( std::move( sl ) );
        }
        else if( type == BS_ITEM_TYPE_DIELECTRIC )
        {
            int subCount = std::max( 1, item->GetSublayersCount() );

            for( int s = 0; s < subCount; ++s )
            {
                STACKUP_LAYER sl;
                sl.kind        = STACKUP_LAYER::KIND::DIELECTRIC;
                sl.layerId     = UNDEFINED_LAYER;
                sl.name        = item->FormatDielectricLayerName().ToStdString();
                sl.material    = item->GetMaterial( s ).ToStdString();
                if( sl.material.empty() )
                    sl.material = "FR4";
                sl.thicknessMm = std::max( 0.02, IuToMm( item->GetThickness( s ) ) );
                sl.epsilonR    = item->GetEpsilonR( s ) > 1.0 ? item->GetEpsilonR( s ) : 4.5;
                sl.lossTangent = std::clamp( item->GetLossTangent( s ), 0.0, 0.5 );
                topToBottom.push_back( std::move( sl ) );
            }
        }
    }

    // Verify we have at least F.Cu and B.Cu; otherwise synthesize KiCad default stackup from board thickness
    bool hasTopCu = false;
    bool hasBotCu = false;

    for( const STACKUP_LAYER& l : topToBottom )
    {
        if( l.kind == STACKUP_LAYER::KIND::COPPER )
        {
            if( l.layerId == F_Cu )
                hasTopCu = true;
            if( l.layerId == B_Cu )
                hasBotCu = true;
        }
    }

    if( !hasTopCu || !hasBotCu )
    {
        topToBottom.clear();
        double totalThick = IuToMm( ds.GetBoardThickness() );

        if( totalThick < 0.1 || totalThick > 20.0 )
            totalThick = 1.6;

        int    cuCount    = std::max( 2, ds.GetCopperLayerCount() );
        double cuThick    = 0.035;
        double dielTotal  = std::max( 0.1, totalThick - cuCount * cuThick );
        double dielEach   = dielTotal / static_cast<double>( cuCount - 1 );

        for( int idx = 0; idx < cuCount; ++idx )
        {
            PCB_LAYER_ID lid = ( idx == 0 ) ? F_Cu
                               : ( idx == cuCount - 1 )
                                       ? B_Cu
                                       : static_cast<PCB_LAYER_ID>( In1_Cu + ( idx - 1 ) );

            STACKUP_LAYER cu;
            cu.kind        = STACKUP_LAYER::KIND::COPPER;
            cu.layerId     = lid;
            cu.name        = LSET::Name( lid ).ToStdString();
            cu.material    = "Copper";
            cu.thicknessMm = cuThick;
            cu.epsilonR    = 1.0;
            cu.lossTangent = 0.0;
            topToBottom.push_back( cu );

            if( idx + 1 < cuCount )
            {
                STACKUP_LAYER diel;
                diel.kind        = STACKUP_LAYER::KIND::DIELECTRIC;
                diel.layerId     = UNDEFINED_LAYER;
                diel.name        = "dielectric " + std::to_string( idx + 1 );
                diel.material    = "FR4";
                diel.thicknessMm = dielEach;
                diel.epsilonR    = 4.5;
                diel.lossTangent = 0.02;
                topToBottom.push_back( diel );
            }
        }
    }

    // Reverse to bottom-up order and assign physical Z elevations (mm)
    std::reverse( topToBottom.begin(), topToBottom.end() );
    double z = 0.0;

    for( STACKUP_LAYER& l : topToBottom )
    {
        l.zBottomMm = z;
        z += l.thicknessMm;
        l.zTopMm = z;
        aModel.stackup.push_back( l );
    }

    aModel.zMinMm = 0.0;
    aModel.zMaxMm = z;
}


static void ExpandBBox( double& aMinX, double& aMaxX, double& aMinY, double& aMaxY,
                        double aX, double aY, double aPad = 0.0 )
{
    aMinX = std::min( aMinX, aX - aPad );
    aMaxX = std::max( aMaxX, aX + aPad );
    aMinY = std::min( aMinY, aY - aPad );
    aMaxY = std::max( aMaxY, aY + aPad );
}


static void ExtractTrackOrArc( const PCB_TRACK* aTrack, BOARD_EM_MODEL& aModel,
                               double& aMinX, double& aMaxX, double& aMinY, double& aMaxY )
{
    if( !aTrack )
        return;

    PCB_LAYER_ID layer = aTrack->GetLayer();
    if( !IsCopperLayer( layer ) )
        return;

    double      widthMm = std::max( 0.05, IuToMm( aTrack->GetWidth() ) );
    std::string netName = aTrack->GetNetname().ToStdString();
    std::string uuid    = aTrack->m_Uuid.AsString().ToStdString();

    if( aTrack->Type() == PCB_ARC_T )
    {
        const PCB_ARC* arc = static_cast<const PCB_ARC*>( aTrack );
        double         x0  = IuToMm( arc->GetStart().x );
        double         y0  = BoardYToEmMm( arc->GetStart().y );
        double         xm  = IuToMm( arc->GetMid().x );
        double         ym  = BoardYToEmMm( arc->GetMid().y );
        double         x1  = IuToMm( arc->GetEnd().x );
        double         y1  = BoardYToEmMm( arc->GetEnd().y );

        // Subdivide arc using quadratic approximation through start, mid, end into 8 segments
        constexpr int kSteps = 8;
        double        px     = x0;
        double        py     = y0;

        for( int s = 1; s <= kSteps; ++s )
        {
            double t  = static_cast<double>( s ) / kSteps;
            double qx = ( 1.0 - t ) * ( 1.0 - t ) * x0 + 2.0 * ( 1.0 - t ) * t * ( 2.0 * xm - 0.5 * ( x0 + x1 ) )
                        + t * t * x1;
            double qy = ( 1.0 - t ) * ( 1.0 - t ) * y0 + 2.0 * ( 1.0 - t ) * t * ( 2.0 * ym - 0.5 * ( y0 + y1 ) )
                        + t * t * y1;

            COPPER_SEGMENT seg;
            seg.layer   = layer;
            seg.x0Mm    = px;
            seg.y0Mm    = py;
            seg.x1Mm    = qx;
            seg.y1Mm    = qy;
            seg.widthMm = widthMm;
            seg.netName = netName;
            seg.uuid    = uuid;
            aModel.segments.push_back( seg );

            ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, px, py, widthMm * 0.5 );
            ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, qx, qy, widthMm * 0.5 );
            px = qx;
            py = qy;
        }

        aModel.itemSummaries.push_back(
                { "Arc", "Arc (" + LSET::Name( layer ).ToStdString() + ")",
                  LSET::Name( layer ).ToStdString(), netName, uuid } );
    }
    else
    {
        COPPER_SEGMENT seg;
        seg.layer   = layer;
        seg.x0Mm    = IuToMm( aTrack->GetStart().x );
        seg.y0Mm    = BoardYToEmMm( aTrack->GetStart().y );
        seg.x1Mm    = IuToMm( aTrack->GetEnd().x );
        seg.y1Mm    = BoardYToEmMm( aTrack->GetEnd().y );
        seg.widthMm = widthMm;
        seg.netName = netName;
        seg.uuid    = uuid;
        aModel.segments.push_back( seg );

        ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, seg.x0Mm, seg.y0Mm, widthMm * 0.5 );
        ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, seg.x1Mm, seg.y1Mm, widthMm * 0.5 );

        aModel.itemSummaries.push_back(
                { "Track", "Track " + std::to_string( static_cast<int>( std::round( widthMm * 1000 ) ) ) + " um",
                  LSET::Name( layer ).ToStdString(), netName, uuid } );
    }
}


static void ExtractVia( const PCB_VIA* aVia, BOARD_EM_MODEL& aModel,
                        double& aMinX, double& aMaxX, double& aMinY, double& aMaxY )
{
    if( !aVia )
        return;

    COPPER_VIA v;
    v.xMm         = IuToMm( aVia->GetPosition().x );
    v.yMm         = BoardYToEmMm( aVia->GetPosition().y );
    v.diameterMm  = std::max( 0.15, IuToMm( aVia->GetWidth( aVia->TopLayer() ) ) );
    v.drillMm     = std::max( 0.08, IuToMm( aVia->GetDrillValue() ) );
    v.topLayer    = aVia->TopLayer();
    v.bottomLayer = aVia->BottomLayer();
    v.netName     = aVia->GetNetname().ToStdString();
    v.uuid        = aVia->m_Uuid.AsString().ToStdString();
    aModel.vias.push_back( v );

    ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, v.xMm, v.yMm, v.diameterMm * 0.5 );
    aModel.itemSummaries.push_back(
            { "Via", "Via " + LSET::Name( v.topLayer ).ToStdString() + "-" + LSET::Name( v.bottomLayer ).ToStdString(),
              LSET::Name( v.topLayer ).ToStdString(), v.netName, v.uuid } );
}


static void ExtractPad( const PAD* aPad, BOARD_EM_MODEL& aModel,
                        double& aMinX, double& aMaxX, double& aMinY, double& aMaxY )
{
    if( !aPad )
        return;

    LSET cuLayers = aPad->GetLayerSet() & LSET::AllCuMask();
    if( !cuLayers.any() )
        return;

    PCB_LAYER_ID padLayer =
            cuLayers[F_Cu] ? F_Cu : ( cuLayers[B_Cu] ? B_Cu : static_cast<PCB_LAYER_ID>( cuLayers.Seq()[0] ) );
    COPPER_PAD p;
    p.xMm          = IuToMm( aPad->GetPosition().x );
    p.yMm          = BoardYToEmMm( aPad->GetPosition().y );
    p.sizeXMm      = std::max( 0.1, IuToMm( aPad->GetSize( padLayer ).x ) );
    p.sizeYMm      = std::max( 0.1, IuToMm( aPad->GetSize( padLayer ).y ) );
    p.angleDeg     = aPad->GetOrientation().AsDegrees();
    p.isRound      = ( aPad->GetShape( padLayer ) == PAD_SHAPE::CIRCLE );
    p.isThrough    = aPad->HasHole() && cuLayers[F_Cu] && cuLayers[B_Cu];
    p.drillMm      = aPad->HasHole() ? IuToMm( aPad->GetDrillSize().x ) : 0.0;
    p.layer        = padLayer;
    p.footprintRef = aPad->GetParentFootprint() ? aPad->GetParentFootprint()->GetReference().ToStdString() : "";
    p.padNumber    = aPad->GetNumber().ToStdString();
    p.netName      = aPad->GetNetname().ToStdString();
    p.uuid         = aPad->m_Uuid.AsString().ToStdString();
    aModel.pads.push_back( p );

    double rad = 0.5 * std::hypot( p.sizeXMm, p.sizeYMm );
    ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, p.xMm, p.yMm, rad );

    std::string label = p.footprintRef.empty() ? ( "Pad " + p.padNumber ) : ( p.footprintRef + ":" + p.padNumber );
    aModel.itemSummaries.push_back( { "Pad", label, LSET::Name( p.layer ).ToStdString(), p.netName, p.uuid } );
}


static void ExtractZone( const ZONE* aZone, BOARD_EM_MODEL& aModel,
                         double& aMinX, double& aMaxX, double& aMinY, double& aMaxY,
                         bool aExpandBounds )
{
    if( !aZone || aZone->GetIsRuleArea() )
        return;

    LSET cuLayers = aZone->GetLayerSet() & LSET::AllCuMask();
    if( !cuLayers.any() )
        return;

    std::string netName = aZone->GetNetname().ToStdString();
    std::string uuid    = aZone->m_Uuid.AsString().ToStdString();

    for( PCB_LAYER_ID layer : cuLayers.CuStack() )
    {
        std::shared_ptr<SHAPE_POLY_SET> polySet = aZone->GetFilledPolysList( layer );
        const SHAPE_POLY_SET*           src     = ( polySet && !polySet->IsEmpty() ) ? polySet.get() : aZone->Outline();

        if( !src || src->IsEmpty() )
            continue;

        for( int oi = 0; oi < src->OutlineCount(); ++oi )
        {
            const SHAPE_LINE_CHAIN& chain = src->COutline( oi );
            if( chain.PointCount() < 3 )
                continue;

            COPPER_POLY cp;
            cp.layer   = layer;
            cp.netName = netName;
            cp.uuid    = uuid;
            cp.verticesMm.reserve( chain.PointCount() );

            for( int pi = 0; pi < chain.PointCount(); ++pi )
            {
                double x = IuToMm( chain.CPoint( pi ).x );
                double y = BoardYToEmMm( chain.CPoint( pi ).y );
                cp.verticesMm.emplace_back( x, y );

                if( aExpandBounds )
                    ExpandBBox( aMinX, aMaxX, aMinY, aMaxY, x, y, 0.0 );
            }

            aModel.polygons.push_back( std::move( cp ) );
        }

        aModel.itemSummaries.push_back(
                { "Zone", "Zone (" + netName + ")", LSET::Name( layer ).ToStdString(), netName, uuid } );
    }
}


static bool IsGroundLikeNet( const std::string& aNet )
{
    std::string u = aNet;
    std::transform( u.begin(), u.end(), u.begin(), ::toupper );
    return u.find( "GND" ) != std::string::npos || u.find( "VSS" ) != std::string::npos
           || u == "0" || u.find( "AGND" ) != std::string::npos
           || u.find( "DGND" ) != std::string::npos || u.find( "PGND" ) != std::string::npos;
}


static PCB_LAYER_ID FindBestReferenceLayer( const BOARD_EM_MODEL& aModel, PCB_LAYER_ID aSignalLayer )
{
    // Prefer an adjacent copper layer that carries a ground polygon or B.Cu/In1.Cu
    for( const COPPER_POLY& poly : aModel.polygons )
    {
        if( poly.layer != aSignalLayer && IsGroundLikeNet( poly.netName ) )
            return poly.layer;
    }

    double sigZ    = aModel.GetCopperLayerZMidMm( aSignalLayer );
    double bestDz  = std::numeric_limits<double>::max();
    PCB_LAYER_ID best = ( aSignalLayer == B_Cu ) ? F_Cu : B_Cu;

    for( const STACKUP_LAYER& l : aModel.stackup )
    {
        if( l.kind != STACKUP_LAYER::KIND::COPPER || l.layerId == aSignalLayer )
            continue;

        double dz = std::abs( 0.5 * ( l.zBottomMm + l.zTopMm ) - sigZ );

        if( dz < bestDz )
        {
            bestDz = dz;
            best   = l.layerId;
        }
    }

    return best;
}


std::vector<PORT_CONFIG> AutoDetectPorts( const BOARD_EM_MODEL& aModel )
{
    std::vector<PORT_CONFIG> ports;

    // 1. Prefer finding two endpoints of the longest signal track chain (non-ground net first)
    const COPPER_SEGMENT* bestSeg = nullptr;
    double                bestLen = -1.0;

    for( const COPPER_SEGMENT& seg : aModel.segments )
    {
        double len = std::hypot( seg.x1Mm - seg.x0Mm, seg.y1Mm - seg.y0Mm );
        double score = IsGroundLikeNet( seg.netName ) ? len * 0.2 : len;

        if( score > bestLen )
        {
            bestLen = score;
            bestSeg = &seg;
        }
    }

    if( bestSeg )
    {
        // Collect all endpoints on the same net & layer to find the two farthest terminals
        std::vector<std::pair<double, double>> pts;
        double                                 avgWidth = bestSeg->widthMm;
        int                                    wCount   = 1;

        for( const COPPER_SEGMENT& seg : aModel.segments )
        {
            if( seg.layer == bestSeg->layer
                && ( bestSeg->netName.empty() || seg.netName == bestSeg->netName ) )
            {
                pts.emplace_back( seg.x0Mm, seg.y0Mm );
                pts.emplace_back( seg.x1Mm, seg.y1Mm );
                avgWidth += seg.widthMm;
                ++wCount;
            }
        }

        avgWidth /= wCount;

        std::pair<double, double> pA = { bestSeg->x0Mm, bestSeg->y0Mm };
        std::pair<double, double> pB = { bestSeg->x1Mm, bestSeg->y1Mm };
        double                    maxDist = -1.0;

        for( size_t i = 0; i < pts.size(); ++i )
        {
            for( size_t j = i + 1; j < pts.size(); ++j )
            {
                double d = std::hypot( pts[j].first - pts[i].first, pts[j].second - pts[i].second );
                if( d > maxDist )
                {
                    maxDist = d;
                    pA      = pts[i];
                    pB      = pts[j];
                }
            }
        }

        // Order left-to-right (or bottom-to-top) so Port 1 is consistently the left/start end
        if( pB.first < pA.first - 1e-4 || ( std::abs( pB.first - pA.first ) <= 1e-4 && pB.second < pA.second ) )
            std::swap( pA, pB );

        PCB_LAYER_ID refLayer = FindBestReferenceLayer( aModel, bestSeg->layer );
        double       portDim  = std::clamp( avgWidth, 0.2, 3.5 );

        PORT_CONFIG p1;
        p1.id             = 1;
        p1.name           = bestSeg->netName.empty() ? "Port 1" : ( "P1 (" + bestSeg->netName + ")" );
        p1.type           = PORT_TYPE::LUMPED;
        p1.xMm            = pA.first;
        p1.yMm            = pA.second;
        p1.widthMm        = portDim;
        p1.lengthMm       = std::min( portDim, std::max( 0.25, maxDist * 0.1 ) );
        p1.signalLayer    = bestSeg->layer;
        p1.referenceLayer = refLayer;
        p1.impedanceOhm   = 50.0;
        p1.active         = true;
        p1.netName        = bestSeg->netName;
        p1.sourceUuid     = bestSeg->uuid;
        ports.push_back( p1 );

        if( maxDist > 0.3 )
        {
            PORT_CONFIG p2   = p1;
            p2.id            = 2;
            p2.name          = bestSeg->netName.empty() ? "Port 2" : ( "P2 (" + bestSeg->netName + ")" );
            p2.xMm           = pB.first;
            p2.yMm           = pB.second;
            p2.active        = false;
            ports.push_back( p2 );
        }

        return ports;
    }

    // 2. Fallback: find two pads on a non-ground net (or any two pads)
    std::vector<const COPPER_PAD*> candPads;
    for( const COPPER_PAD& pad : aModel.pads )
    {
        if( !IsGroundLikeNet( pad.netName ) )
            candPads.push_back( &pad );
    }

    if( candPads.empty() )
    {
        for( const COPPER_PAD& pad : aModel.pads )
            candPads.push_back( &pad );
    }

    if( !candPads.empty() )
    {
        const COPPER_PAD* pad1     = candPads.front();
        PCB_LAYER_ID      refLayer = FindBestReferenceLayer( aModel, pad1->layer );

        PORT_CONFIG p1;
        p1.id             = 1;
        p1.name           = "P1 (" + pad1->footprintRef + ":" + pad1->padNumber + ")";
        p1.type           = PORT_TYPE::LUMPED;
        p1.xMm            = pad1->xMm;
        p1.yMm            = pad1->yMm;
        p1.widthMm        = std::clamp( pad1->sizeXMm, 0.2, 3.0 );
        p1.lengthMm       = std::clamp( pad1->sizeYMm, 0.2, 3.0 );
        p1.signalLayer    = pad1->layer;
        p1.referenceLayer = refLayer;
        p1.impedanceOhm   = 50.0;
        p1.active         = true;
        p1.netName        = pad1->netName;
        p1.sourceUuid     = pad1->uuid;
        ports.push_back( p1 );

        if( candPads.size() >= 2 )
        {
            const COPPER_PAD* pad2 = candPads.back();
            PORT_CONFIG       p2   = p1;
            p2.id                  = 2;
            p2.name                = "P2 (" + pad2->footprintRef + ":" + pad2->padNumber + ")";
            p2.xMm                 = pad2->xMm;
            p2.yMm                 = pad2->yMm;
            p2.active              = false;
            p2.sourceUuid          = pad2->uuid;
            ports.push_back( p2 );
        }
    }

    return ports;
}


// Smoothly fill an interval [aStart, aEnd] with cell sizes bounded by aMaxStep and grading <= aRatio
static void FillGradedInterval( std::vector<double>& aLines, double aStart, double aEnd,
                                double aStartStep, double aEndStep, double aMaxStep, double aRatio )
{
    double span = aEnd - aStart;
    if( span <= 1e-6 )
        return;

    // Build from both ends inward to maintain smooth grading ratio <= aRatio
    std::vector<double> left  = { aStart };
    std::vector<double> right = { aEnd };

    double lPos  = aStart;
    double rPos  = aEnd;
    double lStep = std::min( aStartStep, aMaxStep );
    double rStep = std::min( aEndStep, aMaxStep );

    while( rPos - lPos > lStep + rStep )
    {
        if( lStep <= rStep )
        {
            lPos += lStep;
            left.push_back( lPos );
            lStep = std::min( lStep * aRatio, aMaxStep );
        }
        else
        {
            rPos -= rStep;
            right.push_back( rPos );
            rStep = std::min( rStep * aRatio, aMaxStep );
        }
    }

    // Subdivide remaining gap uniformly if it exceeds the larger neighbor step
    double gap = rPos - lPos;
    double maxAllowed = std::max( { lStep, rStep, 1e-4 } );
    int    nMid       = std::max( 1, static_cast<int>( std::ceil( gap / std::min( maxAllowed, aMaxStep ) ) ) );

    for( int k = 1; k < nMid; ++k )
        left.push_back( lPos + gap * ( static_cast<double>( k ) / nMid ) );

    for( auto it = right.rbegin(); it != right.rend(); ++it )
        left.push_back( *it );

    for( double v : left )
    {
        if( aLines.empty() || v > aLines.back() + 1e-5 )
            aLines.push_back( v );
    }
}


static std::vector<double> BuildAxisLines( const std::vector<double>& aAnchors,
                                           double aFineStepMm, double aCoarseStepMm,
                                           double aPadMm, int aPmlCells, double aRatio,
                                           int aMaxLines )
{
    std::vector<double> sorted = aAnchors;
    std::sort( sorted.begin(), sorted.end() );

    // Merge anchors closer than 0.35 * aFineStepMm to avoid tiny Courant-crushing cells
    std::vector<double> merged;
    double              minGap = std::max( 0.04, aFineStepMm * 0.35 );

    for( double v : sorted )
    {
        if( merged.empty() || v - merged.back() >= minGap )
            merged.push_back( v );
    }

    if( merged.size() < 2 )
    {
        double c = merged.empty() ? 0.0 : merged[0];
        merged   = { c - 2.0, c + 2.0 };
    }

    double domMin = merged.front() - aPadMm;
    double domMax = merged.back() + aPadMm;

    // Auto-scale coarse/fine steps if domain is large so cell counts stay interactive & accurate
    double totalSpan = domMax - domMin;
    double effCoarse = std::max( aCoarseStepMm, totalSpan / std::max( 24.0, static_cast<double>( aMaxLines - 2 * aPmlCells ) ) );
    double effFine   = std::min( effCoarse, std::max( aFineStepMm, totalSpan / std::max( 36.0, static_cast<double>( aMaxLines ) ) ) );

    std::vector<double> lines;
    lines.reserve( static_cast<size_t>( aMaxLines + 2 * aPmlCells ) );

    // Lower PML padding
    double pmlStep = effCoarse;
    for( int p = aPmlCells; p >= 1; --p )
        lines.push_back( domMin - p * pmlStep );

    // Left airbox grading into first anchor
    FillGradedInterval( lines, domMin, merged.front(), effCoarse, effFine, effCoarse, aRatio );

    // Interior intervals between anchors
    for( size_t i = 0; i + 1 < merged.size(); ++i )
        FillGradedInterval( lines, merged[i], merged[i + 1], effFine, effFine, effCoarse, aRatio );

    // Right airbox grading out from last anchor
    FillGradedInterval( lines, merged.back(), domMax, effFine, effCoarse, effCoarse, aRatio );

    // Upper PML padding
    for( int p = 1; p <= aPmlCells; ++p )
        lines.push_back( domMax + p * pmlStep );

    return lines;
}


void BuildGradedMesh( BOARD_EM_MODEL& aModel, const GLOBAL_SETTINGS& aSolverSettings )
{
    // Compute max dielectric permittivity for lambda_min = c / (f_max * sqrt(eps_r))
    double maxEpsR = 1.0;

    for( const STACKUP_LAYER& l : aModel.stackup )
    {
        if( l.kind == STACKUP_LAYER::KIND::DIELECTRIC )
            maxEpsR = std::max( maxEpsR, l.epsilonR );
    }

    double fMaxGHz     = std::max( 0.5, aSolverSettings.fStopGHz );
    double lambdaMinMm = kSpeedOfLightMmGHz / ( fMaxGHz * std::sqrt( maxEpsR ) );

    double cellsPerLambda = 20.0;
    switch( aSolverSettings.GetMeshDensity() )
    {
    case MESH_DENSITY::COARSE: cellsPerLambda = 12.0; break;
    case MESH_DENSITY::MEDIUM: cellsPerLambda = 20.0; break;
    case MESH_DENSITY::FINE:   cellsPerLambda = 30.0; break;
    case MESH_DENSITY::CUSTOM: cellsPerLambda = 20.0; break;
    default:                   cellsPerLambda = 20.0; break;
    }

    double coarseStepMm = lambdaMinMm / cellsPerLambda;
    if( aSolverSettings.GetMeshDensity() == MESH_DENSITY::CUSTOM )
        coarseStepMm = aSolverSettings.customCellMm;

    coarseStepMm = std::clamp( coarseStepMm, 0.15, 2.5 );

    // Fine step resolves trace/port widths cleanly (at least 3 cells across typical microstrip)
    double minTraceWidth = 1.5;
    for( const COPPER_SEGMENT& seg : aModel.segments )
        minTraceWidth = std::min( minTraceWidth, seg.widthMm );
    for( const PORT_CONFIG& port : aModel.ports )
        minTraceWidth = std::min( minTraceWidth, port.widthMm );

    double fineStepMm = std::clamp( std::min( coarseStepMm * 0.5, minTraceWidth / 3.0 ), 0.12, coarseStepMm );
    double ratio      = std::clamp( aSolverSettings.gradedMeshRatio, 1.1, 2.0 );
    double padMm      = std::clamp( aSolverSettings.airboxPaddingMm, 0.5, 25.0 );
    int    pmlCells   = ( aSolverSettings.GetBoundary() == BOUNDARY_TYPE::PML_8 ) ? 6
                        : ( aSolverSettings.GetBoundary() == BOUNDARY_TYPE::MUR ) ? 4
                                                                                  : 2;

    // Collect key X and Y geometry anchors (board region + ports + main trace bounds)
    std::vector<double> xAnchors = { aModel.xMinMm, aModel.xMaxMm };
    std::vector<double> yAnchors = { aModel.yMinMm, aModel.yMaxMm };

    for( const PORT_CONFIG& port : aModel.ports )
    {
        xAnchors.push_back( port.xMm - port.widthMm * 0.5 );
        xAnchors.push_back( port.xMm + port.widthMm * 0.5 );
        yAnchors.push_back( port.yMm - port.lengthMm * 0.5 );
        yAnchors.push_back( port.yMm + port.lengthMm * 0.5 );
    }

    // Add up to 16 segment boundary anchors so key trace edges align cleanly with Yee cells
    size_t segLimit = std::min<size_t>( aModel.segments.size(), 16 );
    for( size_t i = 0; i < segLimit; ++i )
    {
        const COPPER_SEGMENT& seg = aModel.segments[i];
        double                hw  = seg.widthMm * 0.5;
        xAnchors.push_back( std::min( seg.x0Mm, seg.x1Mm ) - hw );
        xAnchors.push_back( std::max( seg.x0Mm, seg.x1Mm ) + hw );
        yAnchors.push_back( std::min( seg.y0Mm, seg.y1Mm ) - hw );
        yAnchors.push_back( std::max( seg.y0Mm, seg.y1Mm ) + hw );
    }

    int maxXY = ( aSolverSettings.GetMeshDensity() == MESH_DENSITY::FINE ) ? 140
                : ( aSolverSettings.GetMeshDensity() == MESH_DENSITY::COARSE ) ? 72
                                                                               : 108;

    aModel.mesh.xLinesMm = BuildAxisLines( xAnchors, fineStepMm, coarseStepMm, padMm, pmlCells, ratio, maxXY );
    aModel.mesh.yLinesMm = BuildAxisLines( yAnchors, fineStepMm, coarseStepMm, padMm, pmlCells, ratio, maxXY );

    // Z mesh: resolve each dielectric layer cleanly (at least 4 Z-cells inside primary substrate!)
    // Treat ultra-thin copper (35 um) as zero-thickness PEC sheets on the exact Z-planes to avoid
    // 35 um Courant timestep bottlenecks (standard openEMS AddMetal sheet-metal practice!).
    std::vector<double> zLines;
    double              zPad     = std::max( padMm, std::max( 2.0, aModel.zMaxMm * 2.0 ) );
    double              zCoarse  = std::clamp( coarseStepMm, 0.25, 1.5 );
    double              zSubStep = std::clamp( aModel.zMaxMm / 5.0, 0.12, 0.45 );

    // Bottom PML + air below B.Cu
    for( int p = pmlCells; p >= 1; --p )
        zLines.push_back( -zPad - p * zCoarse );

    FillGradedInterval( zLines, -zPad, aModel.zMinMm, zCoarse, zSubStep, zCoarse, ratio );

    // Collect copper layer Z-planes inside stackup
    std::vector<double> cuZPlanes = { aModel.zMinMm };
    for( const STACKUP_LAYER& l : aModel.stackup )
    {
        if( l.kind == STACKUP_LAYER::KIND::COPPER )
        {
            double zm = 0.5 * ( l.zBottomMm + l.zTopMm );
            if( zm > cuZPlanes.back() + 0.05 )
                cuZPlanes.push_back( zm );
        }
    }

    if( aModel.zMaxMm > cuZPlanes.back() + 0.05 )
        cuZPlanes.push_back( aModel.zMaxMm );

    for( size_t i = 0; i + 1 < cuZPlanes.size(); ++i )
    {
        double z0   = cuZPlanes[i];
        double z1   = cuZPlanes[i + 1];
        int    nDiv = std::max( 4, static_cast<int>( std::ceil( ( z1 - z0 ) / zSubStep ) ) );
        nDiv        = std::min( nDiv, 12 );

        for( int k = 1; k <= nDiv; ++k )
            zLines.push_back( z0 + ( z1 - z0 ) * ( static_cast<double>( k ) / nDiv ) );
    }

    // Air above F.Cu + Top PML
    FillGradedInterval( zLines, cuZPlanes.back(), cuZPlanes.back() + zPad, zSubStep, zCoarse, zCoarse, ratio );

    for( int p = 1; p <= pmlCells; ++p )
        zLines.push_back( cuZPlanes.back() + zPad + p * zCoarse );

    aModel.mesh.zLinesMm = std::move( zLines );
}


bool ExtractBoardEmModel( const BOARD* aBoard, const PROJECT_SETUP& aSetup,
                          const GLOBAL_SETTINGS& aSolverSettings,
                          const std::vector<const EDA_ITEM*>& aLiveSelection,
                          BOARD_EM_MODEL& aModelOut, std::string* aErrorOut )
{
    if( !aBoard )
    {
        if( aErrorOut )
            *aErrorOut = "No active PCB board loaded.";

        return false;
    }

    aModelOut           = BOARD_EM_MODEL{};
    aModelOut.boardName = aBoard->GetFileName().IsEmpty() ? "Untitled Board" : aBoard->GetFileName().ToStdString();
    aModelOut.scope     = aSetup.scope;

    ExtractStackup( aBoard, aModelOut );

    double minX = std::numeric_limits<double>::max();
    double maxX = std::numeric_limits<double>::lowest();
    double minY = std::numeric_limits<double>::max();
    double maxY = std::numeric_limits<double>::lowest();

    std::set<std::string> uuidFilter( aSetup.selectedItemUuids.begin(), aSetup.selectedItemUuids.end() );
    std::set<std::string> netFilter( aSetup.selectedNetNames.begin(), aSetup.selectedNetNames.end() );

    auto extractItem = [&]( const EDA_ITEM* aItem )
    {
        if( !aItem )
            return;

        switch( aItem->Type() )
        {
        case PCB_TRACE_T:
        case PCB_ARC_T:
            ExtractTrackOrArc( static_cast<const PCB_TRACK*>( aItem ), aModelOut, minX, maxX, minY, maxY );
            break;

        case PCB_VIA_T:
            ExtractVia( static_cast<const PCB_VIA*>( aItem ), aModelOut, minX, maxX, minY, maxY );
            break;

        case PCB_PAD_T:
            ExtractPad( static_cast<const PAD*>( aItem ), aModelOut, minX, maxX, minY, maxY );
            break;

        case PCB_ZONE_T:
            ExtractZone( static_cast<const ZONE*>( aItem ), aModelOut, minX, maxX, minY, maxY, true );
            break;

        case PCB_FOOTPRINT_T:
        {
            const FOOTPRINT* fp = static_cast<const FOOTPRINT*>( aItem );
            for( const PAD* pad : fp->Pads() )
                ExtractPad( pad, aModelOut, minX, maxX, minY, maxY );
            break;
        }

        default:
            break;
        }
    };

    if( aSetup.scope == SIM_SCOPE::SELECTED_ITEMS && !aLiveSelection.empty() )
    {
        for( const EDA_ITEM* item : aLiveSelection )
            extractItem( item );

        // Also include reference/ground zones so microstrip return path is physically present
        for( const ZONE* zone : aBoard->Zones() )
        {
            if( zone && IsGroundLikeNet( zone->GetNetname().ToStdString() ) )
                ExtractZone( zone, aModelOut, minX, maxX, minY, maxY, false );
        }
    }
    else if( aSetup.scope == SIM_SCOPE::SELECTED_ITEMS && !uuidFilter.empty() )
    {
        for( const PCB_TRACK* tr : aBoard->Tracks() )
        {
            if( uuidFilter.count( tr->m_Uuid.AsString().ToStdString() ) )
                extractItem( tr );
        }

        for( const FOOTPRINT* fp : aBoard->Footprints() )
        {
            if( uuidFilter.count( fp->m_Uuid.AsString().ToStdString() ) )
            {
                extractItem( fp );
            }
            else
            {
                for( const PAD* pad : fp->Pads() )
                {
                    if( uuidFilter.count( pad->m_Uuid.AsString().ToStdString() ) )
                        extractItem( pad );
                }
            }
        }

        for( const ZONE* z : aBoard->Zones() )
        {
            if( uuidFilter.count( z->m_Uuid.AsString().ToStdString() ) )
                ExtractZone( z, aModelOut, minX, maxX, minY, maxY, true );
            else if( IsGroundLikeNet( z->GetNetname().ToStdString() ) )
                ExtractZone( z, aModelOut, minX, maxX, minY, maxY, false );
        }
    }
    else if( aSetup.scope == SIM_SCOPE::SELECTED_NETS && !netFilter.empty() )
    {
        for( const PCB_TRACK* tr : aBoard->Tracks() )
        {
            if( netFilter.count( tr->GetNetname().ToStdString() ) )
                extractItem( tr );
        }

        for( const FOOTPRINT* fp : aBoard->Footprints() )
        {
            for( const PAD* pad : fp->Pads() )
            {
                if( netFilter.count( pad->GetNetname().ToStdString() ) )
                    extractItem( pad );
            }
        }

        for( const ZONE* z : aBoard->Zones() )
        {
            std::string zn = z->GetNetname().ToStdString();
            if( netFilter.count( zn ) )
                ExtractZone( z, aModelOut, minX, maxX, minY, maxY, true );
            else if( IsGroundLikeNet( zn ) )
                ExtractZone( z, aModelOut, minX, maxX, minY, maxY, false );
        }
    }
    else
    {
        // Full Board extraction
        for( const PCB_TRACK* tr : aBoard->Tracks() )
            extractItem( tr );

        for( const FOOTPRINT* fp : aBoard->Footprints() )
        {
            for( const PAD* pad : fp->Pads() )
                ExtractPad( pad, aModelOut, minX, maxX, minY, maxY );
        }

        for( const ZONE* z : aBoard->Zones() )
            ExtractZone( z, aModelOut, minX, maxX, minY, maxY, true );
    }

    // Fall back to Edge.Cuts bounding box if selection had no geometry bounds
    if( minX > maxX || minY > maxY )
    {
        BOX2I edgeBox = aBoard->GetBoardEdgesBoundingBox();

        if( edgeBox.GetWidth() > 0 && edgeBox.GetHeight() > 0 )
        {
            minX = IuToMm( edgeBox.GetLeft() );
            maxX = IuToMm( edgeBox.GetRight() );
            minY = BoardYToEmMm( edgeBox.GetBottom() );
            maxY = BoardYToEmMm( edgeBox.GetTop() );
        }
        else
        {
            minX = 0.0;
            maxX = 20.0;
            minY = 0.0;
            maxY = 10.0;
        }
    }

    // Ensure minimum physical substrate span around thin traces
    if( maxX - minX < 4.0 )
    {
        double cx = 0.5 * ( minX + maxX );
        minX      = cx - 2.0;
        maxX      = cx + 2.0;
    }

    if( maxY - minY < 4.0 )
    {
        double cy = 0.5 * ( minY + maxY );
        minY      = cy - 2.0;
        maxY      = cy + 2.0;
    }

    aModelOut.xMinMm = minX;
    aModelOut.xMaxMm = maxX;
    aModelOut.yMinMm = minY;
    aModelOut.yMaxMm = maxY;

    // Use configured ports if present; otherwise auto-detect from extracted copper geometry
    if( !aSetup.ports.empty() )
        aModelOut.ports = aSetup.ports;
    else
        aModelOut.ports = AutoDetectPorts( aModelOut );

    // Include port footprints in XY bounds
    for( const PORT_CONFIG& p : aModelOut.ports )
    {
        aModelOut.xMinMm = std::min( aModelOut.xMinMm, p.xMm - p.widthMm );
        aModelOut.xMaxMm = std::max( aModelOut.xMaxMm, p.xMm + p.widthMm );
        aModelOut.yMinMm = std::min( aModelOut.yMinMm, p.yMm - p.lengthMm );
        aModelOut.yMaxMm = std::max( aModelOut.yMaxMm, p.yMm + p.lengthMm );
    }

    BuildGradedMesh( aModelOut, aSolverSettings );
    return true;
}

} // namespace OPENEMS
