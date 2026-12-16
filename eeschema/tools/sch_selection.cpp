/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2019 CERN
 * Copyright The KiCad Developers, see AUTHORS.TXT for contributors.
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

#include <tools/sch_selection.h>
#include <gal/graphics_abstraction_layer.h>
#include <gal/painter.h>
#include <render_settings.h>
#include <view/view.h>
#include <sch_item.h>
#include <sch_reference_list.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <sch_sheet.h>


SCH_SELECTION::SCH_SELECTION( SCH_SCREEN* aScreen ) :
        SELECTION()
{
    m_screen = aScreen;
}


EDA_ITEM* SCH_SELECTION::GetTopLeftItem( bool onlyModules ) const
{
    EDA_ITEM* topLeftConnectedItem = nullptr;
    VECTOR2I  topLeftConnectedPos;

    EDA_ITEM* topLeftItem = nullptr;
    VECTOR2I  topLeftPos;

    auto processItem =
            []( EDA_ITEM* aItem, EDA_ITEM** aCurrent, VECTOR2I* aCurrentPos )
            {
                VECTOR2I pos = aItem->GetPosition();

                if( ( *aCurrent == nullptr )
                    || ( pos.x < aCurrentPos->x )
                    || ( pos.x == aCurrentPos->x && pos.y < aCurrentPos->y ) )
                {
                    *aCurrent = aItem;
                    *aCurrentPos = pos;
                }
            };

    // Find the leftmost (smallest x coord) and highest (smallest y with the smallest x) item
    // in the selection

    for( EDA_ITEM* item : m_items )
    {
        SCH_ITEM* sch_item = dynamic_cast<SCH_ITEM*>( item );
        SCH_PIN*  pin = dynamic_cast<SCH_PIN*>( item );

        // Prefer connection points (which should remain on grid)

        if( ( sch_item && sch_item->IsConnectable() ) || pin )
            processItem( item, &topLeftConnectedItem, &topLeftConnectedPos );

        processItem( item, &topLeftItem, &topLeftPos );
    }

    if( topLeftConnectedItem )
        return topLeftConnectedItem;
    else
        return topLeftItem;
}


BOX2I SCH_SELECTION::GetBoundingBox() const
{
    BOX2I bbox;

    for( EDA_ITEM* item : m_items )
    {
        if( item->Type() == SCH_SYMBOL_T )
        {
            // Quiet Coverity warning.  The LIB_SYMBOL field container is a Boost ptr_vector
            // so the exception is legit.
            try
            {
                bbox.Merge( static_cast<SCH_SYMBOL*>( item )->GetBoundingBox() );
            }
            catch( const boost::bad_pointer& )
            {
                wxFAIL_MSG( "Invalid pointer." );
            }
        }
        else if( item->Type() == SCH_SHEET_T )
        {
            bbox.Merge( static_cast<SCH_SHEET*>( item )->GetBodyBoundingBox() );
        }
        else
        {
            bbox.Merge( item->GetBoundingBox() );
        }
    }

    return bbox;
}


void SCH_SELECTION::ViewDraw( int aLayer, KIGFX::VIEW* aView ) const
{
    SELECTION::ViewDraw( aLayer, aView );

    if( aLayer != LAYER_SELECT_OVERLAY || aView->GetPainter()->GetSettings()->IsPrinting() )
        return;

    // Draw once per selected owner, independent of zoom and of the item's layer count.
    KIGFX::GAL& gal = *aView->GetGAL();
    KIGFX::GAL_SCOPED_ATTRS attrs( gal, KIGFX::GAL_SCOPED_ATTRS::ALL_ATTRS );
    KIGFX::COLOR4D color = aView->GetPainter()->GetSettings()->GetLayerColor( LAYER_SELECTION_SHADOWS );
    color.a = 1.0;
    const double pixel = aView->ToWorld( 1.0 );

    for( EDA_ITEM* item : m_items )
    {
        if( !item->IsLocked() || item->HasSelectedAncestorGroup() || aView->IsHiddenOnOverlay( item ) )
            continue;

        const BOX2I    bounds = item->GetBoundingBox();
        const VECTOR2D center( bounds.GetRight() + 9 * pixel, bounds.GetTop() - 9 * pixel );

        gal.SetIsFill( false );
        gal.SetIsStroke( true );
        gal.SetStrokeColor( color );
        gal.SetLineWidth( 2 * pixel );
        gal.DrawCircle( center - VECTOR2D( 0, 2 * pixel ), 4 * pixel );
        gal.SetIsStroke( false );
        gal.SetIsFill( true );
        gal.SetFillColor( color );
        gal.DrawRectangle( center - VECTOR2D( 6 * pixel, pixel ), center + VECTOR2D( 6 * pixel, 7 * pixel ) );
        gal.SetFillColor( aView->GetPainter()->GetSettings()->GetBackgroundColor() );
        gal.DrawCircle( center + VECTOR2D( 0, 3 * pixel ), 1.5 * pixel );
    }
}


const std::vector<KIGFX::VIEW_ITEM*> SCH_SELECTION::updateDrawList() const
{
    std::vector<VIEW_ITEM*> items;

    auto addItem =
            [&]( EDA_ITEM* item )
            {
                items.push_back( item );
            };

    // m_items is ordered by address, which would make the draw order vary from run to run
    for( EDA_ITEM* item : GetItemsSortedBySelectionOrder() )
        addItem( item );

    return items;
}
