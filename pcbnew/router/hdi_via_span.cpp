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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include "hdi_via_span.h"

#include <algorithm>
#include <array>
#include <cstdlib>

#include <board.h>
#include <board_design_settings.h>
#include <board_structure.h>
#include <pcb_track.h>


int ViaSpanStackIndex( PCB_LAYER_ID aLayer, int aCopperCount )
{
    if( aCopperCount < 1 || !IsCopperLayer( aLayer ) )
        return -1;

    if( aLayer == F_Cu )
        return 0;

    if( aLayer == B_Cu )
        return aCopperCount > 1 ? aCopperCount - 1 : -1;

    // In1_Cu is the second layer of the stack
    const int index = ( aLayer - In1_Cu ) / 2 + 1;

    return index < aCopperCount - 1 ? index : -1;
}


PCB_LAYER_ID ViaSpanStackLayer( int aIndex, int aCopperCount )
{
    if( aIndex < 0 || aIndex >= aCopperCount )
        return UNDEFINED_LAYER;

    if( aIndex == 0 )
        return F_Cu;

    if( aIndex == aCopperCount - 1 )
        return B_Cu;

    return static_cast<PCB_LAYER_ID>( In1_Cu + 2 * ( aIndex - 1 ) );
}


VIATYPE ClassifyViaSpan( PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount )
{
    const int start = ViaSpanStackIndex( aStart, aCopperCount );
    const int end = ViaSpanStackIndex( aEnd, aCopperCount );

    if( start < 0 || end < 0 || start == end )
        return VIATYPE::THROUGH;

    const int top = std::min( start, end );
    const int bottom = std::max( start, end );

    if( top == 0 && bottom == aCopperCount - 1 )
        return VIATYPE::THROUGH;

    if( bottom - top == 1 )
        return VIATYPE::MICROVIA;

    if( top == 0 || bottom == aCopperCount - 1 )
        return VIATYPE::BLIND;

    return VIATYPE::BURIED;
}


HDI_VIA_SPAN MakeViaSpan( PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount )
{
    HDI_VIA_SPAN span;

    span.m_Start = aStart;
    span.m_End = aEnd;
    span.m_Type = ClassifyViaSpan( aStart, aEnd, aCopperCount );

    if( ViaSpanStackIndex( aStart, aCopperCount ) > ViaSpanStackIndex( aEnd, aCopperCount ) )
        std::swap( span.m_Start, span.m_End );

    return span;
}


std::vector<HDI_VIA_SPAN> CollectBoardViaSpans( const BOARD& aBoard )
{
    const int                 count = aBoard.GetCopperLayerCount();
    std::vector<HDI_VIA_SPAN> spans;

    // A board can contain thousands of copies of the same few spans. Index by
    // physical endpoints and type, preserving first-seen order for equal spans.
    std::array<std::array<unsigned, MAX_CU_LAYERS>, MAX_CU_LAYERS> seen{};

    auto add =
            [&]( PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, VIATYPE aType )
            {
                const int start = ViaSpanStackIndex( aStart, count );
                const int end = ViaSpanStackIndex( aEnd, count );

                if( start < 0 || end < 0 || start == end )
                    return;

                HDI_VIA_SPAN span{ aStart, aEnd, aType };

                if( start > end )
                    std::swap( span.m_Start, span.m_End );

                // A via over the whole stack is a through via whatever it was drawn as
                if( std::min( start, end ) == 0 && std::max( start, end ) == count - 1 )
                    span.m_Type = VIATYPE::THROUGH;

                const int top = std::min( start, end );
                const int bottom = std::max( start, end );
                const unsigned type = static_cast<unsigned>( span.m_Type );

                if( bottom >= MAX_CU_LAYERS || type > static_cast<unsigned>( VIATYPE::THROUGH ) )
                    return;

                const unsigned bit = 1u << type;

                if( seen[top][bottom] & bit )
                    return;

                seen[top][bottom] |= bit;
                spans.push_back( span );
            };

    add( F_Cu, B_Cu, VIATYPE::THROUGH );

    for( const VIA_STACK_PRESET& preset : aBoard.GetDesignSettings().m_ViaStackPresets )
    {
        const int start = ViaSpanStackIndex( preset.m_StartLayer, count );
        const int end = ViaSpanStackIndex( preset.m_EndLayer, count );

        if( start < 0 || end < 0 || start == end )
            continue;

        const int top = std::min( start, end );
        const int bottom = std::max( start, end );

        // The hops of a stack are separate microvias, so any run of them can be built. A run of
        // several routes as one microvia that is expanded into the stack when the route ends,
        // which a staggered stack cannot do.
        for( int first = top; first < bottom; ++first )
        {
            for( int last = first + 1; last <= bottom; ++last )
            {
                if( last - first == 1 || !preset.m_Staggered )
                    add( ViaSpanStackLayer( first, count ), ViaSpanStackLayer( last, count ), VIATYPE::MICROVIA );
            }
        }
    }

    for( const PCB_TRACK* track : aBoard.Tracks() )
    {
        if( track->Type() != PCB_VIA_T )
            continue;

        const PCB_VIA* via = static_cast<const PCB_VIA*>( track );

        // A microvia over several layers is a stack not yet expanded (or an error), not a span
        if( via->GetViaType() == VIATYPE::MICROVIA
            && std::abs( ViaSpanStackIndex( via->TopLayer(), count )
                         - ViaSpanStackIndex( via->BottomLayer(), count ) ) != 1 )
        {
            continue;
        }

        add( via->TopLayer(), via->BottomLayer(), via->GetViaType() );
    }

    std::stable_sort( spans.begin(), spans.end(),
                      [&]( const HDI_VIA_SPAN& aA, const HDI_VIA_SPAN& aB )
                      {
                          const int lenA = ViaSpanStackIndex( aA.m_End, count )
                                           - ViaSpanStackIndex( aA.m_Start, count );
                          const int lenB = ViaSpanStackIndex( aB.m_End, count )
                                           - ViaSpanStackIndex( aB.m_Start, count );

                          if( lenA != lenB )
                              return lenA < lenB;

                          return ViaSpanStackIndex( aA.m_Start, count ) < ViaSpanStackIndex( aB.m_Start, count );
                      } );

    return spans;
}


std::optional<HDI_VIA_SPAN> SelectViaSpan( const std::vector<HDI_VIA_SPAN>& aSpans, PCB_LAYER_ID aFrom,
                                           PCB_LAYER_ID aTo, int aCopperCount )
{
    const int from = ViaSpanStackIndex( aFrom, aCopperCount );
    const int to = ViaSpanStackIndex( aTo, aCopperCount );

    if( from < 0 || to < 0 || from == to )
        return std::nullopt;

    const int top = std::min( from, to );
    const int bottom = std::max( from, to );

    std::optional<HDI_VIA_SPAN> best;
    int                         bestLength = 0;

    for( const HDI_VIA_SPAN& span : aSpans )
    {
        int start = ViaSpanStackIndex( span.m_Start, aCopperCount );
        int end = ViaSpanStackIndex( span.m_End, aCopperCount );

        if( start < 0 || end < 0 )
            continue;

        if( start > end )
            std::swap( start, end );

        if( start > top || end < bottom )
            continue;

        if( !best || end - start < bestLength )
        {
            best = span;
            bestLength = end - start;
        }
    }

    return best;
}


HDI_VIA_SPAN ViaSpanForLayerChange( VIA_SPAN_MODE aMode, const std::vector<HDI_VIA_SPAN>& aBoardSpans,
                                    PCB_LAYER_ID aFrom, PCB_LAYER_ID aTo, int aCopperCount,
                                    const LSET& aAvailable )
{
    const HDI_VIA_SPAN through{ F_Cu, B_Cu, VIATYPE::THROUGH };

    if( aMode == VIA_SPAN_MODE::SMALLEST )
    {
        if( ViaSpanStackIndex( aFrom, aCopperCount ) < 0 || ViaSpanStackIndex( aTo, aCopperCount ) < 0
            || aFrom == aTo )
        {
            return through;
        }

        return MakeViaSpan( aFrom, aTo, aCopperCount );
    }

    if( aMode == VIA_SPAN_MODE::BOARD_SPANS )
    {
        std::vector<HDI_VIA_SPAN> usable;

        for( const HDI_VIA_SPAN& span : aBoardSpans )
        {
            // The through span is the fallback below, and it ends where the region's copper does
            if( span.m_Type == VIATYPE::THROUGH )
                continue;

            if( aAvailable.Contains( span.m_Start ) && aAvailable.Contains( span.m_End ) )
                usable.push_back( span );
        }

        if( std::optional<HDI_VIA_SPAN> span = SelectViaSpan( usable, aFrom, aTo, aCopperCount ) )
            return *span;
    }

    return through;
}


std::optional<VIA_STACK_PRESET> StackPresetForSpan( const BOARD& aBoard, const HDI_VIA_SPAN& aSpan )
{
    const int count = aBoard.GetCopperLayerCount();
    const int start = ViaSpanStackIndex( aSpan.m_Start, count );
    const int end = ViaSpanStackIndex( aSpan.m_End, count );

    if( aSpan.m_Type != VIATYPE::MICROVIA || start < 0 || end < 0 || std::abs( end - start ) < 2 )
        return std::nullopt;

    for( const VIA_STACK_PRESET& preset : aBoard.GetDesignSettings().m_ViaStackPresets )
    {
        if( preset.m_Staggered )
            continue;

        const int presetStart = ViaSpanStackIndex( preset.m_StartLayer, count );
        const int presetEnd = ViaSpanStackIndex( preset.m_EndLayer, count );

        if( presetStart < 0 || presetEnd < 0 )
            continue;

        if( std::min( presetStart, presetEnd ) <= std::min( start, end )
            && std::max( presetStart, presetEnd ) >= std::max( start, end ) )
        {
            VIA_STACK_PRESET run = preset;

            run.m_StartLayer = aSpan.m_Start;
            run.m_EndLayer = aSpan.m_End;
            return run;
        }
    }

    return std::nullopt;
}


VIATYPE ExplicitViaType( VIATYPE aRequested, PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount )
{
    const int start = ViaSpanStackIndex( aStart, aCopperCount );
    const int end = ViaSpanStackIndex( aEnd, aCopperCount );

    if( aRequested == VIATYPE::THROUGH || start < 0 || end < 0 || start == end )
        return aRequested;

    const int top = std::min( start, end );
    const int bottom = std::max( start, end );

    if( top == 0 && bottom == aCopperCount - 1 )
        return VIATYPE::THROUGH;

    if( aRequested == VIATYPE::BLIND || aRequested == VIATYPE::BURIED )
        return ( top > 0 && bottom < aCopperCount - 1 ) ? VIATYPE::BURIED : VIATYPE::BLIND;

    return aRequested;
}


PCB_LAYER_ID MicroviaTargetLayer( PCB_LAYER_ID aCurrent, PCB_LAYER_ID aPairTop, PCB_LAYER_ID aPairBottom,
                                  int aCopperCount )
{
    const int current = ViaSpanStackIndex( aCurrent, aCopperCount );
    const int toward = ViaSpanStackIndex( aCurrent == aPairTop ? aPairBottom : aPairTop, aCopperCount );

    if( current < 0 || toward < 0 || current == toward )
        return UNDEFINED_LAYER;

    return ViaSpanStackLayer( current + ( toward > current ? 1 : -1 ), aCopperCount );
}


LSET RegionCopperLayers( const BOARD& aBoard, const VECTOR2I& aPoint )
{
    const LSET             enabled = LSET::AllCuMask( aBoard.GetCopperLayerCount() );
    const BOARD_STRUCTURE& structure = aBoard.GetBoardStructure();

    if( structure.Empty() )
        return enabled;

    const BOARD_STRUCTURE_REGION* region = structure.RegionAt( aPoint );

    if( !region )
        return enabled;

    const BOARD_STRUCTURE_STACK* stack = structure.StackForRegion( *region );

    if( !stack || stack->copper_layers.empty() )
        return enabled;

    LSET layers;

    for( int layer : stack->copper_layers )
    {
        if( layer >= 0 && layer < PCB_LAYER_ID_COUNT && enabled.test( layer ) )
            layers.set( layer );
    }

    // A stack naming no layer of this board says nothing about it
    return layers.none() ? enabled : layers;
}
