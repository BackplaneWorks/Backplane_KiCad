/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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

#pragma once

#include <algorithm>
#include <memory>
#include <vector>
#include <wx/clntdata.h>
#include <wx/timer.h>
#include <class_draw_panel_gal.h>
#include <eda_item.h>
#include <tool/selection.h>
#include <view/view.h>


// The frame's private timer owns this cue. Never toggle the real selection:
// the user can start a move, switch sheets or select something else mid-pulse.
class CROSS_PROBE_FLASH final : public wxClientData
{
public:
    explicit CROSS_PROBE_FLASH( KIGFX::VIEW& aView ) : m_overlay( aView.MakeOverlay() ) {}

    static bool Start( wxTimer& aTimer, EDA_DRAW_PANEL_GAL& aCanvas, const SELECTION& aSelection,
                       std::vector<KIID>& aIds, int& aPhase )
    {
        aTimer.Stop();
        aTimer.SetClientObject( nullptr );
        aIds.clear();
        aPhase = 0;

        if( aSelection.Empty() || !aCanvas.GetView() )
            return false;

        for( const EDA_ITEM* item : aSelection )
        {
            if( item->IsMoving() )
                return false;

            aIds.push_back( item->m_Uuid );
        }

        if( !aTimer.Start( 85, wxTIMER_CONTINUOUS ) )
            return false;

        auto* cue = new CROSS_PROBE_FLASH( *aCanvas.GetView() );
        aTimer.SetClientObject( cue );
        cue->draw( aCanvas, aSelection, aPhase );
        return true;
    }

    static bool Tick( wxTimer& aTimer, EDA_DRAW_PANEL_GAL* aCanvas, const SELECTION* aSelection,
                      const std::vector<KIID>& aIds, int& aPhase )
    {
        auto* cue = static_cast<CROSS_PROBE_FLASH*>( aTimer.GetClientObject() );

        if( cue && aCanvas && aCanvas->GetView() && aSelection && ++aPhase < 6
            && std::equal( aSelection->begin(), aSelection->end(), aIds.begin(), aIds.end(),
                           []( const EDA_ITEM* aItem, const KIID& aId )
                           {
                               return !aItem->IsMoving() && aItem->m_Uuid == aId;
                           } ) )
        {
            cue->draw( *aCanvas, *aSelection, aPhase );
            return true;
        }

        aTimer.Stop();
        // VIEW_ITEM destruction unlinks the overlay even if the view was reset.
        aTimer.SetClientObject( nullptr );

        if( aCanvas )
            aCanvas->Refresh();

        return false;
    }

private:
    void draw( EDA_DRAW_PANEL_GAL& aCanvas, const SELECTION& aSelection, int aPhase )
    {
        KIGFX::VIEW* view = aCanvas.GetView();
        const double unit = view->ToWorld( aCanvas.FromDIP( 16 ) ) / 16.0;
        const BOX2I  bounds = aSelection.GetBoundingBox();
        BOX2D        box( bounds.GetOrigin(), bounds.GetSize() );
        box.Inflate( ( 15 - 2 * aPhase ) * unit );

        // Contract toward the target and fade. Keep a contrasting edge on
        // both light schematic paper and dark copper layers.
        const double alpha = 1.0 - aPhase / 6.0;
        const double arm = std::min( { 12 * unit, box.GetWidth() / 3, box.GetHeight() / 3 } );

        m_overlay->Clear();
        m_overlay->SetIsFill( false );
        m_overlay->SetIsStroke( true );

        for( bool outline : { true, false } )
        {
            m_overlay->SetLineWidth( ( outline ? 4 : 2 ) * unit );
            m_overlay->SetStrokeColor( outline ? KIGFX::COLOR4D( 0.05, 0.12, 0.18, 0.8 * alpha )
                                               : KIGFX::COLOR4D( 0.2, 0.9, 1.0, alpha ) );

            for( int dx : { -1, 1 } )
            {
                for( int dy : { -1, 1 } )
                {
                    VECTOR2D corner( dx > 0 ? box.GetLeft() : box.GetRight(),
                                     dy > 0 ? box.GetTop() : box.GetBottom() );
                    m_overlay->Line( corner, corner + VECTOR2D( dx * arm, 0 ) );
                    m_overlay->Line( corner, corner + VECTOR2D( 0, dy * arm ) );
                }
            }
        }

        // VIEW_OVERLAY always spans the view. No spatial index updates are needed.
        view->MarkTargetDirty( KIGFX::TARGET_OVERLAY );
        aCanvas.Refresh();
    }

    std::shared_ptr<KIGFX::VIEW_OVERLAY> m_overlay;
};
