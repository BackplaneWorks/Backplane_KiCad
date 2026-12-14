/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
 *
 * Copyright (C) 2013-2014 CERN
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * Author: Tomasz Wlostowski <tomasz.wlostowski@cern.ch>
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

#include <algorithm>
#include <thread_pool.h>

#include "pns_index.h"
#include "pns_router.h"

namespace PNS {


void INDEX::Add( ITEM* aItem )
{
    if( !m_allItems.insert( aItem ).second )
        return;

    const PNS_LAYER_RANGE& range = aItem->Layers();
    assert( range.Start() != -1 && range.End() != -1 );

    if( m_subIndices.size() <= static_cast<size_t>( range.End() ) )
    {
        int startIdx = static_cast<int>( m_subIndices.size() );

        for( int i = startIdx; i <= range.End(); ++i )
            m_subIndices.emplace_back( std::make_unique<ITEM_SHAPE_INDEX>( i ) );
    }

    if( !m_deferred )
    {
        for( int i = range.Start(); i <= range.End(); ++i )
            m_subIndices[i]->Add( aItem );
    }

    NET_HANDLE net = aItem->Net();

    if( net )
        m_netMap[net].push_back( aItem );
}


void INDEX::SetDeferred( bool aDeferred )
{
    m_deferred = aDeferred;
}


void INDEX::BuildSpatialIndex()
{
    const size_t numLayers = m_subIndices.size();

    if( numLayers == 0 || m_allItems.empty() )
        return;

    // Group items by sub-index layer using a flat vector indexed by layer ID
    std::vector<std::vector<std::pair<ITEM*, BOX2I>>> layerItems( numLayers );

    for( ITEM* item : m_allItems )
    {
        const PNS_LAYER_RANGE& range = item->Layers();

        for( int i = range.Start(); i <= range.End(); ++i )
        {
            if( static_cast<size_t>( i ) < numLayers )
            {
                BOX2I box = boundingBox( item, i );
                layerItems[i].emplace_back( item, box );
            }
        }
    }

    std::vector<size_t> activeLayers;
    activeLayers.reserve( numLayers );

    for( size_t i = 0; i < numLayers; ++i )
    {
        if( !layerItems[i].empty() )
            activeLayers.push_back( i );
    }

    // Bulk load each sub-index (parallel across independent layers when worthwhile)
    if( activeLayers.size() > 1 && m_allItems.size() > 64 )
    {
        thread_pool& tp = GetKiCadThreadPool();
        auto         futures = tp.submit_loop(
                size_t( 0 ), activeLayers.size(),
                [&]( const size_t idx )
                {
                    const size_t layerId = activeLayers[idx];
                    m_subIndices[layerId]->BulkLoad( layerItems[layerId] );
                },
                activeLayers.size() );
        futures.wait();
    }
    else
    {
        for( size_t layerId : activeLayers )
            m_subIndices[layerId]->BulkLoad( layerItems[layerId] );
    }
}


void INDEX::Remove( ITEM* aItem )
{
    // Lines sharing a segment each add and remove it
    if( !m_allItems.erase( aItem ) )
        return;

    const PNS_LAYER_RANGE& range = aItem->Layers();
    assert( range.Start() != -1 && range.End() != -1 );

    if( m_subIndices.size() <= static_cast<size_t>( range.End() ) )
        return;

    for( int i = range.Start(); i <= range.End(); ++i )
    {
        // A miss would leave the tree pointing at an item its node is about to free
        bool removed = m_subIndices[i]->Remove( aItem );
        wxASSERT_MSG( removed || m_deferred, wxS( "Router item missing from its spatial index" ) );
    }

    NET_HANDLE net = aItem->Net();

    if( net )
    {
        auto it = m_netMap.find( net );

        if( it != m_netMap.end() )
        {
            NET_ITEMS_LIST& list = it->second;
            auto            itemIt = std::find( list.begin(), list.end(), aItem );

            if( itemIt != list.end() )
            {
                *itemIt = list.back();
                list.pop_back();
            }
        }
    }
}


void INDEX::Replace( ITEM* aOldItem, ITEM* aNewItem )
{
    Remove( aOldItem );
    Add( aNewItem );
}


INDEX::NET_ITEMS_LIST* INDEX::GetItemsForNet( NET_HANDLE aNet )
{
    auto it = m_netMap.find( aNet );

    if( it == m_netMap.end() )
        return nullptr;

    return &it->second;
}

};
