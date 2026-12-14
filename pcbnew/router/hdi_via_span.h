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

#ifndef HDI_VIA_SPAN_H
#define HDI_VIA_SPAN_H

#include <optional>
#include <vector>

#include <layer_ids.h>
#include <lset.h>
#include <math/vector2d.h>
#include <pcb_track_types.h>

class BOARD;
struct VIA_STACK_PRESET;


/**
 * What via the router drops when the layer is changed while routing.
 */
enum class VIA_SPAN_MODE
{
    THROUGH = 0,     ///< Always a through via (stock behaviour)
    BOARD_SPANS = 1, ///< The shortest span the board defines that reaches both layers
    SMALLEST = 2     ///< Exactly the two layers: microvia, blind or buried as the geometry says
};


/**
 * A via span: the two copper layers a via type runs between, ordered top to bottom.
 */
struct HDI_VIA_SPAN
{
    PCB_LAYER_ID m_Start = F_Cu;
    PCB_LAYER_ID m_End = B_Cu;
    VIATYPE      m_Type = VIATYPE::THROUGH;

    bool operator==( const HDI_VIA_SPAN& aOther ) const = default;
};


/**
 * Position of a copper layer in the physical stack, 0 for F_Cu and @a aCopperCount - 1 for
 * B_Cu. -1 for a layer that is not copper or not in a stack of that size.
 */
int ViaSpanStackIndex( PCB_LAYER_ID aLayer, int aCopperCount );

/**
 * The copper layer at a position in the physical stack, the inverse of ViaSpanStackIndex.
 * UNDEFINED_LAYER outside the stack.
 */
PCB_LAYER_ID ViaSpanStackLayer( int aIndex, int aCopperCount );

/**
 * The via type the geometry of a span calls for: F_Cu to B_Cu is a through via, adjacent
 * layers a microvia, a span from one outer layer a blind via, a span between inner layers a
 * buried via. THROUGH for layers that are not in the stack.
 */
VIATYPE ClassifyViaSpan( PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount );

/**
 * The span from @a aStart to @a aEnd, ordered top to bottom, of the type its geometry calls
 * for (see ClassifyViaSpan).
 */
HDI_VIA_SPAN MakeViaSpan( PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount );

/**
 * The via spans a board defines, shortest first: the through span, the microvia stack presets
 * of Board Setup (each hop, and every run of hops of a stack that is not staggered), and
 * every span a via already on the board uses. Each span appears once.
 */
std::vector<HDI_VIA_SPAN> CollectBoardViaSpans( const BOARD& aBoard );

/**
 * The span of @a aSpans with the fewest layers that reaches both @a aFrom and @a aTo. Among
 * spans of equal length the earlier in the list wins. Nothing when no span reaches both or the layers are the same.
 */
std::optional<HDI_VIA_SPAN> SelectViaSpan( const std::vector<HDI_VIA_SPAN>& aSpans, PCB_LAYER_ID aFrom,
                                           PCB_LAYER_ID aTo, int aCopperCount );

/**
 * The span a layer change from @a aFrom to @a aTo drops in @a aMode. A board span that would
 * leave the copper @a aAvailable (the layers the rigid-flex region carries) is passed over,
 * and where nothing else fits the answer is the through span.
 */
HDI_VIA_SPAN ViaSpanForLayerChange( VIA_SPAN_MODE aMode, const std::vector<HDI_VIA_SPAN>& aBoardSpans,
                                    PCB_LAYER_ID aFrom, PCB_LAYER_ID aTo, int aCopperCount,
                                    const LSET& aAvailable );

/**
 * For a microvia span of several layers, the Board Setup stack preset that builds it, cut down
 * to the span. Nothing for any other span or when no stacked (not staggered) preset covers it.
 */
std::optional<VIA_STACK_PRESET> StackPresetForSpan( const BOARD& aBoard, const HDI_VIA_SPAN& aSpan );

/**
 * The type of a via placed by one of the explicit via commands between two layers. A via over
 * the whole stack is a through via; a blind or buried via is buried when both its layers are
 * inner layers and blind otherwise. Anything else, and layers not in the stack, keep
 * @a aRequested.
 */
VIATYPE ExplicitViaType( VIATYPE aRequested, PCB_LAYER_ID aStart, PCB_LAYER_ID aEnd, int aCopperCount );

/**
 * The layer a microvia placed from @a aCurrent goes to when none is named: the next layer
 * toward the other side of the routing layer pair (toward @a aPairTop from a layer not in the
 * pair), since a microvia joins adjacent layers. UNDEFINED_LAYER when there is no such layer.
 */
PCB_LAYER_ID MicroviaTargetLayer( PCB_LAYER_ID aCurrent, PCB_LAYER_ID aPairTop, PCB_LAYER_ID aPairBottom,
                                  int aCopperCount );

/**
 * The copper layers present at a point: those of the rigid-flex region there, or every
 * enabled copper layer on a board with no physical structure or outside all its regions.
 */
LSET RegionCopperLayers( const BOARD& aBoard, const VECTOR2I& aPoint );

#endif // HDI_VIA_SPAN_H
