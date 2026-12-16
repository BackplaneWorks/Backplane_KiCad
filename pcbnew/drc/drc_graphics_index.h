// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <board.h>
#include <footprint.h>
#include <unordered_map>

/**
 * Group adjacent footprint shapes without reordering the drawing deque.
 * A RunTests pass holds the board immutable between cache generation and
 * the last provider. Outside that scope (including worker threads) the
 * ordinary per-item traversal remains available.
 */
struct DRC_GRAPHICS_INDEX
{
    struct RUN
    {
        LSET   layers;
        size_t count;
    };

    explicit DRC_GRAPHICS_INDEX( BOARD* aBoard ) :
            board( aBoard ), timestamp( board->GetTimeStamp() )
    {
        for( FOOTPRINT* fp : board->Footprints() )
        {
            const auto& drawings = fp->GraphicalItems();

            if( drawings.size() < 64 )
                continue;

            auto& runs = groups[fp];

            for( BOARD_ITEM* item : drawings )
            {
                if( item->Type() != PCB_SHAPE_T )
                {
                    // One ungrouped item. Its actual type may dispatch to
                    // several callbacks, for example a table and its cells.
                    runs.push_back( { {}, 0 } );
                    continue;
                }

                LSET layers = item->GetLayerSet();

                if( !runs.empty() && runs.back().count && runs.back().layers == layers )
                    ++runs.back().count;
                else
                    runs.push_back( { layers, 1 } );
            }
        }
    }

    BOARD* board;
    int    timestamp;
    std::unordered_map<FOOTPRINT*, std::vector<RUN>> groups;

    inline static thread_local const DRC_GRAPHICS_INDEX* current = nullptr;
};
