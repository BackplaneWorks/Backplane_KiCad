// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <cstdio>
#include <ctime>

namespace kperf
{
enum TAG { LOAD, SCENE, LAYERS, BVH, PREVIEW, TRACE, SHADING, BLUR, PNG,
           MOVE, WALK, SHOVE, OPTIMIZE, HEAD, LIMIT, COUNT };
struct Counters
{
    int64_t times[COUNT]{};
    unsigned calls[COUNT]{};
    unsigned expired = 0;
};

inline thread_local Counters counters;
inline thread_local unsigned serial;

inline int64_t nanos()
{
    timespec t{};
    clock_gettime( CLOCK_MONOTONIC, &t );
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

struct Timer
{
    TAG tag;
    int64_t begin;
    bool running = true;
    Timer( TAG t ) : tag( t ), begin( nanos() )
    {
        if( tag == MOVE )
            counters = {};
    }
    void stop()
    {
        if( !running )
            return;
        running = false;
        int64_t ns = nanos() - begin;
        if( tag < MOVE )
        {
            fprintf( stderr, "PROFILE_PHASE %d %ld\n", int( tag ), long( ns ) );
            return;
        }
        counters.times[tag] += ns;
        counters.calls[tag]++;
        if( tag == MOVE )
        {
            fprintf( stderr, "PROFILE_MOVE %u", ++serial );
            for( int i = MOVE; i < COUNT; ++i )
                fprintf( stderr, " %ld %u", long( counters.times[i] ), counters.calls[i] );
            fprintf( stderr, " %u\n", counters.expired );
        }
    }
    ~Timer() { stop(); }
};
}
