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

#include <tools/interactive_rotation.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <optional>

#include <board_commit.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_barcode.h>
#include <pcb_grid_item.h>
#include <pcb_group.h>
#include <pcb_reference_image.h>
#include <pcb_shape.h>
#include <pcb_table.h>
#include <pcb_track.h>
#include <tools/pcb_selection.h>
#include <trigo.h>
#include <zone.h>


namespace
{
// KiCad's board Y axis points down, while a positive rotation is counterclockwise.
EDA_ANGLE direction( const VECTOR2D& aStart, const VECTOR2D& aEnd )
{
    return -EDA_ANGLE( aEnd - aStart );
}


std::optional<EDA_ANGLE> itemOrientation( const EDA_ITEM* aItem )
{
    if( const auto* pad = dynamic_cast<const PAD*>( aItem ) )
        return pad->GetOrientation();

    if( const auto* text = dynamic_cast<const EDA_TEXT*>( aItem ) )
        return text->GetTextAngle();

    if( const auto* image = dynamic_cast<const PCB_REFERENCE_IMAGE*>( aItem ) )
        return image->GetReferenceImage().GetOrientation();

    if( const auto* grid = dynamic_cast<const PCB_GRID_ITEM*>( aItem ) )
        return grid->GetOrientation();

    if( const auto* code = dynamic_cast<const PCB_BARCODE*>( aItem ) )
        return code->GetAngle();

    if( const auto* table = dynamic_cast<const PCB_TABLE*>( aItem ) )
    {
        if( table->GetRowCount() && table->GetColCount() )
            return table->GetCell( 0, 0 )->GetTextAngle();
    }

    if( const auto* track = dynamic_cast<const PCB_TRACK*>( aItem ) )
    {
        if( track->GetStart() != track->GetEnd() )
            return direction( track->GetStart(), track->GetEnd() );
    }

    if( const auto* shape = dynamic_cast<const PCB_SHAPE*>( aItem ) )
    {
        switch( shape->GetShape() )
        {
        case SHAPE_T::RECTANGLE:
            return ANGLE_0;

        case SHAPE_T::POLY:
            if( shape->GetPolyShape().TotalVertices() >= 2 )
                return direction( shape->GetPolyShape().CVertex( 0 ), shape->GetPolyShape().CVertex( 1 ) );

            break;

        case SHAPE_T::ELLIPSE:
        case SHAPE_T::ELLIPSE_ARC:
            return -shape->GetEllipseRotation();

        default:
            return direction( shape->GetStart(), shape->GetEnd() );
        }
    }

    if( const auto* zone = dynamic_cast<const ZONE*>( aItem ) )
    {
        if( zone->GetNumCorners() >= 2 )
            return direction( zone->GetCornerPosition( 0 ), zone->GetCornerPosition( 1 ) );
    }

    return std::nullopt;
}


// Use one stable reference for the entire selection, never snap members independently.
// Prefer a footprint even when a box selection picked up a trace or via first.
EDA_ANGLE selectionOrientation( const std::vector<EDA_ITEM*>& aItems )
{
    for( const EDA_ITEM* item : aItems )
    {
        if( const auto* fp = dynamic_cast<const FOOTPRINT*>( item ) )
            return fp->GetOrientation();
    }

    for( const EDA_ITEM* item : aItems )
    {
        if( const auto* group = dynamic_cast<const PCB_GROUP*>( item ) )
        {
            const auto members = group->GetBoardItems();
            std::vector<EDA_ITEM*> ordered( members.begin(), members.end() );

            // Group membership is unordered. Use an order invariant under rotation.
            std::sort( ordered.begin(), ordered.end(),
                       []( EDA_ITEM* a, EDA_ITEM* b ) { return a->m_Uuid < b->m_Uuid; } );

            if( !ordered.empty() )
                return selectionOrientation( ordered );
        }

        if( auto angle = itemOrientation( item ) )
            return *angle;
    }

    // Directionless items such as vias still define an axis as a pair.
    for( const EDA_ITEM* item : aItems )
    {
        if( item->GetPosition() != aItems.front()->GetPosition() )
            return direction( aItems.front()->GetPosition(), item->GetPosition() );
    }

    return ANGLE_0;
}
} // namespace


INTERACTIVE_ROTATION::INTERACTIVE_ROTATION( const PCB_SELECTION& aSelection, const VECTOR2I& aPivot ) :
        m_selection( aSelection ),
        m_pivot( aPivot ),
        m_initial( selectionOrientation( aSelection.GetItemsSortedBySelectionOrder() ) )
{
}


void INTERACTIVE_ROTATION::Start( const VECTOR2D& aCursor )
{
    m_referenceRay = aCursor == VECTOR2D( m_pivot ) ? m_initial : direction( m_pivot, aCursor );
}


void INTERACTIVE_ROTATION::Update( const VECTOR2D& aCursor )
{
    if( aCursor != VECTOR2D( m_pivot ) )
        m_delta = ( direction( m_pivot, aCursor ) - m_referenceRay ).Normalize180();
}


void INTERACTIVE_ROTATION::Step( EDA_ANGLE aSignedStep )
{
    if( aSignedStep.IsZero() )
        return;

    // In units of the signed step, both directions advance to the next integer.
    // Allow for round-off when a previously snapped angle is read back.
    double index = Orientation() / aSignedStep;

    if( std::abs( index - std::round( index ) ) < 1e-9 )
        index = std::round( index );

    m_delta = aSignedStep * ( std::floor( index ) + 1 ) - m_initial;
    m_delta.Normalize180();
}


bool INTERACTIVE_ROTATION::Apply( BOARD_COMMIT& aCommit, unsigned aPadding ) const
{
    if( m_delta.IsZero() || m_selection.Empty() )
        return false;

    // Check every corner in double precision before modifying any member. At
    // arbitrary angles the opposite diagonal alone can miss the extreme point.
    const double limit = std::numeric_limits<int>::max() - aPadding;

    for( EDA_ITEM* item : m_selection )
    {
        const BOX2I box = item->ViewBBox();

        for( double x : { box.GetLeft(), box.GetRight() } )
        {
            for( double y : { box.GetTop(), box.GetBottom() } )
            {
                VECTOR2D point( x, y );
                RotatePoint( point, VECTOR2D( m_pivot ), m_delta );

                if( std::abs( point.x ) > limit || std::abs( point.y ) > limit )
                    return false;
            }
        }
    }

    for( EDA_ITEM* item : m_selection )
    {
        if( auto* boardItem = dynamic_cast<BOARD_ITEM*>( item ) )
        {
            aCommit.Modify( boardItem, nullptr, RECURSE_MODE::RECURSE );
            boardItem->Rotate( m_pivot, m_delta );
            boardItem->Normalize();

            if( auto* fp = dynamic_cast<FOOTPRINT*>( boardItem ) )
                fp->InvalidateComponentClassCache();
        }
    }

    return true;
}
