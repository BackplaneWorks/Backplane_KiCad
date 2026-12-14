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

using KIGFX::COLOR4D;


SKETCH_ROUTE_OVERLAY::SKETCH_ROUTE_OVERLAY() :
        EDA_ITEM( NOT_USED ),
        m_ribbonColor( 0.25, 0.75, 1.0, 1.0 )
{
}


void SKETCH_ROUTE_OVERLAY::SetGuide( const SHAPE_LINE_CHAIN& aGuide, int aHalfWidth )
{
    m_guide = aGuide;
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
        const double px = 1.0 / gal.GetWorldScale();

        gal.SetLayerDepth( gal.GetMinDepth() );

        if( m_ribbon.OutlineCount() > 0 )
        {
            gal.SetIsFill( true );
            gal.SetIsStroke( false );
            gal.SetFillColor( m_ribbonColor.WithAlpha( 0.16 ) );
            gal.DrawPolygon( m_ribbon );

            gal.SetIsFill( false );
            gal.SetIsStroke( true );
            gal.SetLineWidth( 1.5 * px );
            gal.SetStrokeColor( m_ribbonColor.WithAlpha( 0.55 ) );

            for( int i = 0; i < m_ribbon.OutlineCount(); i++ )
                gal.DrawPolyline( m_ribbon.COutline( i ) );
        }

        gal.SetIsFill( false );
        gal.SetIsStroke( true );

        if( m_guide.PointCount() >= 2 )
        {
            gal.SetLineWidth( 2.5 * px );
            gal.SetStrokeColor( m_ribbonColor.WithAlpha( 0.95 ) );
            gal.DrawPolyline( m_guide );

            // An arrow head: the bundle runs the way the guide was drawn
            const VECTOR2D tip = m_guide.CLastPoint();
            VECTOR2D       dir = tip - VECTOR2D( m_guide.CPoint( -2 ) );

            if( dir.EuclideanNorm() > 0 )
            {
                dir = dir.Resize( 12.0 * px );

                const VECTOR2D side( -dir.y * 0.5, dir.x * 0.5 );

                gal.DrawLine( tip, tip - dir + side );
                gal.DrawLine( tip, tip - dir - side );
            }
        }

        // Picked connections: the ratsnest line made plain, with a ring on each end
        gal.SetLineWidth( 2.0 * px );
        gal.SetStrokeColor( COLOR4D( 1.0, 0.92, 0.35, 0.9 ) );

        for( const LINK& link : m_picked )
        {
            gal.DrawLine( link.m_a, link.m_b );
            gal.DrawCircle( link.m_a, 5.0 * px );
            gal.DrawCircle( link.m_b, 5.0 * px );
        }

        // Unrouted after an attempt: red, with a cross at each end
        gal.SetLineWidth( 2.5 * px );
        gal.SetStrokeColor( COLOR4D( 1.0, 0.25, 0.2, 0.95 ) );

        for( const LINK& link : m_failed )
        {
            gal.DrawLine( link.m_a, link.m_b );

            for( const VECTOR2I& end : { link.m_a, link.m_b } )
            {
                const VECTOR2D c( end );
                const double   r = 6.0 * px;

                gal.DrawLine( c + VECTOR2D( -r, -r ), c + VECTOR2D( r, r ) );
                gal.DrawLine( c + VECTOR2D( -r, r ), c + VECTOR2D( r, -r ) );
            }
        }

        if( m_pickStroke.size() >= 2 )
        {
            gal.SetLineWidth( 6.0 * px );
            gal.SetStrokeColor( COLOR4D( 1.0, 0.92, 0.35, 0.45 ) );

            for( size_t i = 0; i + 1 < m_pickStroke.size(); i++ )
                gal.DrawLine( m_pickStroke[i], m_pickStroke[i + 1] );
        }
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

        KIGFX::PREVIEW::DrawTextNextToCursor( aView, m_cursor, quadrant, m_hud,
                                              aLayer == LAYER_SELECT_OVERLAY );
    }
}
