// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <chrono>
#include <ctime>
#include <dlfcn.h>
#include <iostream>

int64_t cpuTime()
{
    timespec t;
    clock_gettime( CLOCK_PROCESS_CPUTIME_ID, &t );
    return int64_t( t.tv_sec ) * 1000000000 + t.tv_nsec;
}

template<typename F>
void measure( F aFn )
{
    static auto region = reinterpret_cast<void (*)( int )>( dlsym( RTLD_DEFAULT, "perf_region" ) );
    using CLOCK = std::chrono::steady_clock;
    if( region )
        region( 1 );

    int64_t cpu = cpuTime();
    auto start = CLOCK::now();
    aFn();
    auto end = CLOCK::now();
    cpu = cpuTime() - cpu;

    if( region )
        region( 0 );

    std::cout << "KPERF " << std::chrono::duration_cast<std::chrono::nanoseconds>( end - start ).count()
              << ' ' << cpu << '\n';
}
