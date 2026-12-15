/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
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


#include "sketch_route_overlay.h"

#include <gal/graphics_abstraction_layer.h>
#include <geometry/corner_strategy.h>
#include <layer_ids.h>
#include <preview_items/preview_utils.h>
#include <view/view.h>

#include <wx/arrstr.h>

using KIGFX::COLOR4D;


SKETCH_ROUTE_OVERLAY::SKETCH_ROUTE_OVERLAY() :
        EDA_ITEM( NOT_USED ),
        m_ribbonColor( 0.25, 0.75, 1.0, 1.0 ),
        m_guideMuted( false )
{
}


void SKETCH_ROUTE_OVERLAY::SetGuide( const SHAPE_LINE_CHAIN& aGuide, int aHalfWidth, bool aMuted )
{
    m_guide = aGuide;
    m_guideMuted = aMuted;
    m_ribbon.RemoveAllContours();

    if( m_guide.PointCount() < 2 || aHalfWidth <= 0 )
        return;

    // The error only shapes the round ends and corners of a translucent band
    m_ribbon.OffsetLineChain( m_guide, aHalfWidth, CORNER_STRATEGY::ROUND_ALL_CORNERS,
                              std::max( 1, aHalfWidth / 16 ), true );
    m_ribbon.CacheTriangulation();
}


const BOX2I SKETCH_ROUTE_OVERLAY::ViewBBox() const
{
    // Drawn while a tool runs, and the text's size depends on the zoom
    BOX2I bbox;
    bbox.SetMaximum();
    return bbox;
}


std::vector<int> SKETCH_ROUTE_OVERLAY::ViewGetLayers() const
{
    return { LAYER_SELECT_OVERLAY, LAYER_GP_OVERLAY };
}


void SKETCH_ROUTE_OVERLAY::ViewDraw( int aLayer, KIGFX::VIEW* aView ) const
{
    KIGFX::GAL& gal = *aView->GetGAL();

    // The text goes on both layers (its shadow under it); the shapes on one
    if( aLayer == LAYER_GP_OVERLAY )
    {
        const double  px = 1.0 / gal.GetWorldScale();
        const COLOR4D edge( 0.0, 0.0, 0.0, 0.6 );
        const COLOR4D white( 1.0, 1.0, 1.0, 1.0 );
        const COLOR4D pickColor( 1.0, 0.84, 0.2, 1.0 );
        const COLOR4D failColor( 1.0, 0.3, 0.25, 1.0 );
        const COLOR4D offerColor( 0.35, 1.0, 0.95, 1.0 );

        // What is drawn later has to come out on top, with a canvas that goes by depth as well
        // as with one that goes by order: so each thing gets a depth of its own, nearer the
        // later it is drawn.  Level 0 is the nearest.
        auto level =
                [&]( double aLevel )
                {
                    gal.SetLayerDepth( gal.GetMinDepth() + 0.05 * aLevel );
                };

        // A line of a width in pixels with a dark edge, which reads on copper of any colour
        auto line =
                [&]( const VECTOR2D& aA, const VECTOR2D& aB, double aWidthPx, const COLOR4D& aColor,
                     double aLevel )
                {
                    gal.SetIsFill( false );
                    gal.SetIsStroke( true );
                    level( aLevel + 0.5 );
                    gal.SetLineWidth( ( aWidthPx + 3.0 ) * px );
                    gal.SetStrokeColor( edge );
                    gal.DrawLine( aA, aB );
                    level( aLevel );
                    gal.SetLineWidth( aWidthPx * px );
                    gal.SetStrokeColor( aColor );
                    gal.DrawLine( aA, aB );
                };

        auto dot =
                [&]( const VECTOR2D& aAt, double aRadiusPx, const COLOR4D& aColor, double aLevel )
                {
                    level( aLevel );
                    gal.SetIsFill( true );
                    gal.SetIsStroke( true );
                    gal.SetLineWidth( 1.5 * px );
                    gal.SetStrokeColor( edge );
                    gal.SetFillColor( aColor );
                    gal.DrawCircle( aAt, aRadiusPx * px );
                };

        // The routes on offer: a glow around each, and a bright core, so that what Enter would
        // add stands apart from the tracks the board has
        if( !m_previewTracks.empty() || !m_previewVias.empty() )
        {
            gal.SetIsFill( false );
            gal.SetIsStroke( true );
            gal.SetStrokeColor( offerColor.WithAlpha( 0.4 ) );
            level( 12 );

            for( const TRACK& track : m_previewTracks )
            {
                gal.SetLineWidth( track.m_width + 6.0 * px );
                gal.DrawLine( track.m_seg.A, track.m_seg.B );
            }

            level( 11 );
            gal.SetLineWidth( 1.5 * px );
            gal.SetStrokeColor( white.WithAlpha( 0.95 ) );

            for( const TRACK& track : m_previewTracks )
                gal.DrawLine( track.m_seg.A, track.m_seg.B );

            gal.SetLineWidth( 2.0 * px );
            gal.SetStrokeColor( white.WithAlpha( 0.95 ) );

            for( const VIA& via : m_previewVias )
                gal.DrawCircle( via.m_pos, via.m_diameter / 2.0 + 3.0 * px );
        }

        if( m_ribbon.OutlineCount() > 0 && !m_guideMuted )
        {
            level( 10 );
            gal.SetIsFill( true );
            gal.SetIsStroke( false );
            gal.SetFillColor( m_ribbonColor.WithAlpha( 0.28 ) );
            gal.DrawPolygon( m_ribbon );

            level( 9 );
            gal.SetIsFill( false );
            gal.SetIsStroke( true );
            gal.SetLineWidth( 1.0 * px );
            gal.SetStrokeColor( white.WithAlpha( 0.6 ) );

            for( int i = 0; i < m_ribbon.OutlineCount(); i++ )
                gal.DrawPolyline( m_ribbon.COutline( i ) );
        }

        if( m_guide.PointCount() >= 2 )
        {
            if( m_guideMuted )
            {
                level( 9 );
                gal.SetIsFill( false );
                gal.SetIsStroke( true );
                gal.SetLineWidth( 1.0 * px );
                gal.SetStrokeColor( white.WithAlpha( 0.35 ) );
                gal.DrawPolyline( m_guide );
            }
            else
            {
                for( int i = 0; i + 1 < m_guide.PointCount(); i++ )
                    line( m_guide.CPoint( i ), m_guide.CPoint( i + 1 ), 2.5, white, 7 );

                // Where it starts, and an arrow head: the bundle runs the way the guide was drawn
                dot( m_guide.CPoint( 0 ), 4.0, white, 6 );

                const VECTOR2D tip = m_guide.CLastPoint();
                VECTOR2D       dir = tip - VECTOR2D( m_guide.CPoint( -2 ) );

                if( dir.EuclideanNorm() > 0 )
                {
                    dir = dir.Resize( 14.0 * px );

                    const VECTOR2D side( -dir.y * 0.45, dir.x * 0.45 );
                    const VECTOR2D head[3] = { tip + dir * 0.4, tip - dir + side, tip - dir - side };

                    level( 6 );
                    gal.SetIsFill( true );
                    gal.SetIsStroke( true );
                    gal.SetLineWidth( 1.5 * px );
                    gal.SetStrokeColor( edge );
                    gal.SetFillColor( white );
                    gal.DrawPolygon( head, 3 );
                }
            }
        }

        // Picked connections: the ratsnest line made plain, with a dot on each pad it joins
        for( const LINK& link : m_picked )
            line( link.m_a, link.m_b, 2.0, pickColor, 4 );

        for( const LINK& link : m_picked )
        {
            dot( link.m_a, 4.5, pickColor, 3 );
            dot( link.m_b, 4.5, pickColor, 3 );
        }

        // Unrouted after an attempt: red, with a cross at each end
        for( const LINK& link : m_failed )
        {
            line( link.m_a, link.m_b, 2.5, failColor, 2 );

            for( const VECTOR2I& end : { link.m_a, link.m_b } )
            {
                const VECTOR2D c( end );
                const double   r = 6.0 * px;

                line( c + VECTOR2D( -r, -r ), c + VECTOR2D( r, r ), 2.5, failColor, 2 );
                line( c + VECTOR2D( -r, r ), c + VECTOR2D( r, -r ), 2.5, failColor, 2 );
            }
        }

        // The sweep that is picking
        for( size_t i = 0; i + 1 < m_pickStroke.size(); i++ )
            line( m_pickStroke[i], m_pickStroke[i + 1], 3.5, pickColor.WithAlpha( 0.9 ), 0 );
    }

    if( !m_hud.IsEmpty() )
    {
        gal.ResetTextAttributes();

        // The text goes left of and above the cursor, unless the cursor is where that would
        // run it off the canvas
        const BOX2D viewport = aView->GetViewport();
        VECTOR2D    quadrant( 1, 1 );

        if( !gal.IsFlippedX() && m_cursor.x < viewport.GetX() + viewport.GetWidth() * 0.5 )
            quadrant.x = -1;

        if( m_cursor.y < viewport.GetY() + viewport.GetHeight() * 0.2 )
            quadrant.y = -1;

        wxArrayString lines;
        lines.Add( m_hud );

        KIGFX::PREVIEW::DrawTextNextToCursor( aView, m_cursor, quadrant, lines,
                                              aLayer == LAYER_SELECT_OVERLAY );
    }
}
