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

#ifndef PCBNEW_LAYER_PAIR_UX_H
#define PCBNEW_LAYER_PAIR_UX_H

#include <algorithm>
#include <cstddef>
#include <span>
#include <utility>
#include <vector>

#include <wx/string.h>
#include <wx/translation.h>

#include <layer_ids.h>
#include <lseq.h>
#include <lset.h>
#include <project/board_project_settings.h>

namespace LAYER_PAIR_UX
{

enum class SPAN_KIND
{
    SAME_LAYER,
    THROUGH,
    MICROVIA,
    BLIND,
    BURIED
};


inline int CopperStackIndex( PCB_LAYER_ID aLayer, int aCopperCount )
{
    if( aCopperCount <= 0 || !IsCopperLayer( aLayer ) )
        return -1;

    LSEQ stack = LSET::AllCuMask( aCopperCount ).CuStack();

    for( size_t i = 0; i < stack.size(); ++i )
    {
        if( stack[i] == aLayer )
            return static_cast<int>( i );
    }

    return -1;
}


inline SPAN_KIND ClassifyPairSpan( PCB_LAYER_ID aTop, PCB_LAYER_ID aBottom, int aCopperCount )
{
    if( aTop == aBottom )
        return SPAN_KIND::SAME_LAYER;

    if( aCopperCount <= 2 )
        return SPAN_KIND::THROUGH;

    int idxA = CopperStackIndex( aTop, aCopperCount );
    int idxB = CopperStackIndex( aBottom, aCopperCount );

    if( idxA < 0 || idxB < 0 )
        return SPAN_KIND::THROUGH;

    int lo = std::min( idxA, idxB );
    int hi = std::max( idxA, idxB );

    if( lo == 0 && hi == aCopperCount - 1 )
        return SPAN_KIND::THROUGH;

    if( hi - lo == 1 )
        return SPAN_KIND::MICROVIA;

    if( lo == 0 || hi == aCopperCount - 1 )
        return SPAN_KIND::BLIND;

    return SPAN_KIND::BURIED;
}


inline wxString SpanBadge( SPAN_KIND aKind )
{
    switch( aKind )
    {
    case SPAN_KIND::THROUGH:    return _( "Through" );
    case SPAN_KIND::MICROVIA:   return _( "uVia" );
    case SPAN_KIND::BLIND:      return _( "Blind" );
    case SPAN_KIND::BURIED:     return _( "Buried" );
    case SPAN_KIND::SAME_LAYER: return wxEmptyString;
    }

    return wxEmptyString;
}


inline wxString FormatLayerPairTooltip( const wxString& aTopName, const wxString& aBottomName,
                                        SPAN_KIND aKind )
{
    wxString badge = SpanBadge( aKind );
    wxString pairText = wxString::Format( wxS( "%s \u2194 %s" ), aTopName, aBottomName );

    if( badge.IsEmpty() )
    {
        return wxString::Format( _( "Layer pair: %s (right-click for quick switch)" ), pairText );
    }

    return wxString::Format( _( "Layer pair: %s [%s] (right-click for quick switch)" ),
                             pairText, badge );
}


struct QUICK_PAIR_ENTRY
{
    PCB_LAYER_ID m_Top = F_Cu;
    PCB_LAYER_ID m_Bottom = B_Cu;
    SPAN_KIND    m_Kind = SPAN_KIND::THROUGH;
    wxString     m_PresetName;
    bool         m_IsPreset = false;
    bool         m_IsActive = false;
};


inline wxString FormatQuickPairLabel( const wxString& aTopName, const wxString& aBottomName,
                                      const QUICK_PAIR_ENTRY& aEntry )
{
    wxString badge = SpanBadge( aEntry.m_Kind );
    wxString pairText = badge.IsEmpty()
            ? wxString::Format( wxS( "%s \u2194 %s" ), aTopName, aBottomName )
            : wxString::Format( wxS( "%s \u2194 %s  [%s]" ), aTopName, aBottomName, badge );

    if( !aEntry.m_PresetName.IsEmpty() )
        return wxString::Format( wxS( "%s \u2014 %s" ), aEntry.m_PresetName, pairText );

    return pairText;
}


inline std::vector<QUICK_PAIR_ENTRY> BuildQuickLayerPairs(
        const LSEQ& aCopperStack, std::span<const LAYER_PAIR_INFO> aPresets,
        const LAYER_PAIR& aActivePair )
{
    std::vector<QUICK_PAIR_ENTRY> result;
    const int cuCount = static_cast<int>( aCopperStack.size() );

    if( cuCount < 2 )
        return result;

    auto containsLayer = [&]( PCB_LAYER_ID aLayer ) -> bool
    {
        return std::find( aCopperStack.begin(), aCopperStack.end(), aLayer ) != aCopperStack.end();
    };

    auto alreadyAdded = [&]( PCB_LAYER_ID a, PCB_LAYER_ID b ) -> bool
    {
        LAYER_PAIR candidate( a, b );

        for( const QUICK_PAIR_ENTRY& existing : result )
        {
            if( LAYER_PAIR( existing.m_Top, existing.m_Bottom ).HasSameLayers( candidate ) )
                return true;
        }

        return false;
    };

    for( const LAYER_PAIR_INFO& info : aPresets )
    {
        if( !info.IsEnabled() )
            continue;

        const LAYER_PAIR& pair = info.GetLayerPair();
        PCB_LAYER_ID a = pair.GetLayerA();
        PCB_LAYER_ID b = pair.GetLayerB();

        if( a == b || !containsLayer( a ) || !containsLayer( b ) || alreadyAdded( a, b ) )
            continue;

        QUICK_PAIR_ENTRY entry;
        entry.m_Top = a;
        entry.m_Bottom = b;
        entry.m_Kind = ClassifyPairSpan( a, b, cuCount );
        entry.m_PresetName = info.GetName().value_or( wxEmptyString );
        entry.m_IsPreset = true;
        entry.m_IsActive = pair.HasSameLayers( aActivePair );
        result.push_back( std::move( entry ) );
    }

    PCB_LAYER_ID outerTop = aCopperStack.front();
    PCB_LAYER_ID outerBot = aCopperStack.back();

    if( outerTop != outerBot && !alreadyAdded( outerTop, outerBot ) )
    {
        QUICK_PAIR_ENTRY entry;
        entry.m_Top = outerTop;
        entry.m_Bottom = outerBot;
        entry.m_Kind = ClassifyPairSpan( outerTop, outerBot, cuCount );
        entry.m_IsPreset = false;
        entry.m_IsActive = LAYER_PAIR( outerTop, outerBot ).HasSameLayers( aActivePair );
        result.push_back( std::move( entry ) );
    }

    if( cuCount > 2 )
    {
        for( int i = 0; i + 1 < cuCount; ++i )
        {
            PCB_LAYER_ID a = aCopperStack[i];
            PCB_LAYER_ID b = aCopperStack[i + 1];

            if( a == b || alreadyAdded( a, b ) )
                continue;

            QUICK_PAIR_ENTRY entry;
            entry.m_Top = a;
            entry.m_Bottom = b;
            entry.m_Kind = ClassifyPairSpan( a, b, cuCount );
            entry.m_IsPreset = false;
            entry.m_IsActive = LAYER_PAIR( a, b ).HasSameLayers( aActivePair );
            result.push_back( std::move( entry ) );
        }
    }

    PCB_LAYER_ID actA = aActivePair.GetLayerA();
    PCB_LAYER_ID actB = aActivePair.GetLayerB();

    if( actA != actB && containsLayer( actA ) && containsLayer( actB ) && !alreadyAdded( actA, actB ) )
    {
        QUICK_PAIR_ENTRY entry;
        entry.m_Top = actA;
        entry.m_Bottom = actB;
        entry.m_Kind = ClassifyPairSpan( actA, actB, cuCount );
        entry.m_IsPreset = false;
        entry.m_IsActive = true;
        result.push_back( std::move( entry ) );
    }

    return result;
}

} // namespace LAYER_PAIR_UX

#endif // PCBNEW_LAYER_PAIR_UX_H
