/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2016 Mario Luzeiro <mrluzeiro@ua.pt>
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

/**
 * @file  3d_fastmath.cpp
 * @brief
 */


#include "3d_fastmath.h"


// Fast Float Random Numbers
// a small and fast implementation for random float numbers in the range [-1,1]
// References : Posted by dominik.ries[AT]gmail[DOT]com
// http://www.musicdsp.org/showone.php?id=273


// Keep the original recurrences, but give each work item a reproducible
// stream, independent of the scheduling order. Unsigned multiplication
// defines the wraparound used by the original signed generator.
static thread_local uint32_t s_randSeed = 1;
static thread_local unsigned long s_nextRandSeed = 1;


void SeedRaytracingSamples( uint32_t aX, uint32_t aY )
{
    // Mix adjacent tile positions before using them as multiplicative seeds.
    uint32_t seed = aX * 0x9e3779b9u + aY * 0x85ebca6bu + 1;
    seed ^= seed >> 16;
    seed *= 0x7feb352du;
    seed ^= seed >> 15;
    seed *= 0x846ca68bu;
    seed ^= seed >> 16;

    s_randSeed = seed | 1u;
    s_nextRandSeed = seed;
}



// fast rand float, using full 32bit precision
// returns in the range [-1, 1] (not confirmed)
float Fast_RandFloat()
{
    s_randSeed *= 16807;

    return static_cast<float>( static_cast<int32_t>( s_randSeed ) ) * 4.6566129e-010f;
}


// Fast rand, as described here:
// http://wiki.osdev.org/Random_Number_Generator


int Fast_rand( void ) // RAND_MAX assumed to be 32767
{
    s_nextRandSeed = s_nextRandSeed * 1103515245 + 12345;

    return (unsigned int)(s_nextRandSeed >>  16) & 0x7FFF;
}

void Fast_srand( unsigned int seed )
{
    s_nextRandSeed = seed;
}
