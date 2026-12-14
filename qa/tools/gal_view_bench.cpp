// SPDX-License-Identifier: GPL-2.0-or-later
// Headless VIEW::UpdateItems benchmark. Link against kigal and its wx dependencies.
// Feed segment endpoints (mm) from a current-format board, e.g.
// awk '$1=="(segment"{getline; x=$2; y=$3; getline; print x,y+0,$2,$3+0}' board.kicad_pcb | ./gal_view_bench
// Each item models one track's bounds on a noncached layer. No GPU or painting time.

#include <chrono>
#include <functional>
#include <iostream>
#include <memory>
#include <vector>

#include <gal/gal_display_options.h>
#include <gal/graphics_abstraction_layer.h>
#include <view/view.h>

using namespace KIGFX;

struct SEGMENT_ITEM : VIEW_ITEM
{
    BOX2I bounds;
    std::function<void()> onVisit;
    mutable int visits = 0;

    wxString GetClass() const override { return wxS( "segment" ); }
    const BOX2I ViewBBox() const override { return bounds; }

    std::vector<int> ViewGetLayers() const override
    {
        ++visits;

        if( onVisit )
            onVisit();

        return { 0 };
    }
};


int main()
{
    GAL_DISPLAY_OPTIONS options;
    GAL                 gal( options );
    VIEW                view;

    view.SetGAL( &gal );
    view.Clear(); // Remove the default cached preview group before running without a painter.
    view.SetLayerTarget( 0, TARGET_NONCACHED );
    view.SyncLayerVisibilityCache();

    std::vector<std::unique_ptr<SEGMENT_ITEM>> items;
    std::vector<VIEW_ITEM*>                    batch;
    double                                     x, y, u, v;

    while( std::cin >> x >> y >> u >> v )
    {
        auto item = std::make_unique<SEGMENT_ITEM>();
        item->bounds.SetOrigin( VECTOR2I( x * 1e6, y * 1e6 ) );
        item->bounds.SetEnd( VECTOR2I( u * 1e6, v * 1e6 ) );
        item->bounds.Normalize();
        batch.push_back( item.get() );
        items.push_back( std::move( item ) );
    }

    if( items.size() < 32 )
        return 2;

    view.AddBatch( batch );
    view.UpdateItems();

    // Registration order must survive reversed queue order, removal, and a callback
    // flagging an intermediate slot during invalidation.
    std::vector<int> order;
    items[0]->onVisit = [&]
    {
        order.push_back( 0 );
        view.Update( items[1].get(), APPEARANCE );
    };
    items[1]->onVisit = [&] { order.push_back( 1 ); };
    items[2]->onVisit = [&] { order.push_back( 2 ); };

    for( int i : { 3, 2, 0 } )
        view.Update( items[i].get(), APPEARANCE );

    view.Remove( items[3].get() );
    view.UpdateItems();

    if( order != std::vector<int>{ 0, 1, 2 } )
        return 1;

    for( int i : { 0, 1, 2 } )
        items[i]->onVisit = {};

    view.Add( items[3].get() );
    view.UpdateItems();

    for( size_t count : { 1u, 8u, 32u } )
    {
        for( auto& item : items )
            item->visits = 0;

        constexpr int frames = 1000;
        auto          start = std::chrono::steady_clock::now();

        for( int frame = 0; frame < frames; ++frame )
        {
            for( size_t j = count; j > 0; --j )
            {
                auto* item = items[( frame * 17 + j * items.size() / count ) % items.size()].get();
                view.Update( item, APPEARANCE );
                view.Update( item, COLOR );
            }

            view.UpdateItems();
        }

        auto elapsed = std::chrono::steady_clock::now() - start;
        size_t visits = 0;

        for( auto& item : items )
            visits += item->visits;

        if( visits != count * frames )
            return 1;

        std::cout << items.size() << " segments, " << count << " dirty, "
                  << std::chrono::duration<double, std::micro>( elapsed ).count() / frames
                  << " us/update\n";
    }

    view.Clear();
}
