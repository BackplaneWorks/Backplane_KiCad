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
        m_mouseDelta = ( direction( m_pivot, aCursor ) - m_referenceRay ).Normalize180();

    if( !Typing() )
        m_delta = m_mouseDelta;
}


void INTERACTIVE_ROTATION::Step( EDA_ANGLE aSignedStep )
{
    if( aSignedStep.IsZero() )
        return;

    m_text.clear();
    m_caret = m_anchor = 0;
    m_valid = true;

    // In units of the signed step, both directions advance to the next integer.
    // Allow for round-off when a previously snapped angle is read back.
    double index = Orientation() / aSignedStep;

    if( std::abs( index - std::round( index ) ) < 1e-9 )
        index = std::round( index );

    m_delta = aSignedStep * ( std::floor( index ) + 1 ) - m_initial;
    m_delta.Normalize180();
}


wxString INTERACTIVE_ROTATION::Readout() const
{
    if( Typing() )
        return m_text;

    const double degrees = std::round( Orientation().AsDegrees() * 100 ) / 100;
    wxString     value = wxString::FromCDouble( degrees == 0 ? 0 : degrees, 2 );

    while( value.EndsWith( "0" ) )
        value.RemoveLast();

    if( value.EndsWith( "." ) )
        value.RemoveLast();

    return value;
}


void INTERACTIVE_ROTATION::SelectAll()
{
    // Selecting the readout must not round the actual preview.
    m_text = Readout();
    m_anchor = 0;
    m_caret = m_text.size();
}


INTERACTIVE_ROTATION::RESULT INTERACTIVE_ROTATION::Key( int aKey, bool aShift )
{
    if( aKey >= WXK_NUMPAD0 && aKey <= WXK_NUMPAD9 )
        aKey = '0' + aKey - WXK_NUMPAD0;

    size_t first = std::min( m_anchor, m_caret );
    size_t last = std::max( m_anchor, m_caret );

    switch( aKey )
    {
    case WXK_ESCAPE:
        return RESULT::CANCEL;

    case WXK_RETURN:
    case WXK_NUMPAD_ENTER:
        return CanAccept() ? RESULT::ACCEPT : RESULT::EDIT;

    case WXK_CONTROL_A:
        SelectAll();
        return RESULT::EDIT;

    case WXK_HOME:
    case WXK_END:
    case WXK_LEFT:
    case WXK_RIGHT:
        if( !Typing() )
            return RESULT::PASS;

        if( aKey == WXK_HOME )
            m_caret = 0;
        else if( aKey == WXK_END )
            m_caret = m_text.size();
        else if( !aShift && first != last )
            m_caret = aKey == WXK_LEFT ? first : last;
        else if( aKey == WXK_LEFT && m_caret > 0 )
            --m_caret;
        else if( aKey == WXK_RIGHT && m_caret < m_text.size() )
            ++m_caret;

        if( !aShift )
            m_anchor = m_caret;

        return RESULT::EDIT;

    case WXK_ADD:
    case WXK_NUMPAD_ADD: aKey = '+'; break;
    case WXK_SUBTRACT:
    case WXK_NUMPAD_SUBTRACT: aKey = '-'; break;
    case ',':
    case WXK_DECIMAL:
    case WXK_NUMPAD_SEPARATOR:
    case WXK_NUMPAD_DECIMAL: aKey = '.'; break;
    case WXK_NUMPAD_DELETE: aKey = WXK_DELETE; break;
    default: break;
    }

    wxString replacement;

    if( aKey == WXK_BACK || aKey == WXK_DELETE )
    {
        if( !Typing() )
            return RESULT::EDIT; // Never delete board items during entry.

        if( first == last )
        {
            if( aKey == WXK_BACK && first > 0 )
                --first;
            else if( aKey == WXK_DELETE && last < m_text.size() )
                ++last;
            else if( aKey == WXK_DELETE )
                first = 0; // Delete at the end clears the field.
            else
                return RESULT::EDIT;
        }
    }
    else if( ( aKey >= '0' && aKey <= '9' ) || aKey == '.' || aKey == '+' || aKey == '-' )
    {
        replacement += static_cast<char>( aKey );
    }
    else
    {
        return RESULT::PASS;
    }

    wxString next = m_text.Left( first ) + replacement + m_text.Mid( last );

    // Keep the field compact and reject misplaced signs or a second decimal.
    if( next.size() > 16 || next.find_first_of( "+-", 1 ) != wxString::npos
        || next.Freq( '.' ) > 1 )
    {
        return RESULT::EDIT;
    }

    m_text = next;
    m_caret = m_anchor = first + replacement.size();
    double degrees = 0;
    m_valid = !Typing() || m_text.ToCDouble( &degrees );

    if( !Typing() )
        m_delta = m_mouseDelta;
    else if( m_valid )
        m_delta = ( EDA_ANGLE( degrees, DEGREES_T ).Normalize180() - m_initial ).Normalize180();

    return RESULT::EDIT;
}


bool INTERACTIVE_ROTATION::Apply( BOARD_COMMIT& aCommit, unsigned aPadding ) const
{
    if( !CanAccept() || m_delta.IsZero() || m_selection.Empty() )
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
