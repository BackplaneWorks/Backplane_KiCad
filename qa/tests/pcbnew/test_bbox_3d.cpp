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
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <boost/test/unit_test.hpp>

#include <3d_rendering/raytracing/shapes3D/bbox_3d.h>
#include <3d_rendering/raytracing/accelerators/bvh_ray_test.h>
#include <3d_fastmath.h>
#include <3d_rendering/raytracing/accelerators/bvh_pbrt.h>
#include <3d_rendering/raytracing/shapes3D/plane_3d.h>
#include <random>


BOOST_AUTO_TEST_SUITE( BBox3D )


BOOST_AUTO_TEST_CASE( MaxDimensionUsesLongestAxis )
{
    const BBOX_3D bbox( SFVEC3F( 0.0f, 0.0f, 0.0f ), SFVEC3F( 10.0f, 2.0f, 5.0f ) );

    BOOST_CHECK_EQUAL( bbox.MaxDimension(), 0u );
}


BOOST_AUTO_TEST_CASE( WideTraversalUsesOriginalOrderForTies )
{
    CONTAINER_3D objects;
    auto* first = new XY_PLANE( SFVEC3F( 1, 0, 0 ), 6, 6 );
    objects.Add( first );
    objects.Add( new XY_PLANE( SFVEC3F( -1, 0, 0 ), 6, 6 ) );

    for( int i = 0; i < 300; ++i )
        objects.Add( new XY_PLANE( SFVEC3F( i + 20, i % 5, i % 3 ), 1, 1 ) );

    BVH_PBRT tree( objects, 8, SPLITMETHOD::MIDDLE );

    for( float dx : { -0.25f, 0.0f, 0.25f } )
    {
        for( float dy : { -0.25f, 0.0f, 0.25f } )
        {
            for( float dz : { -1.0f, 1.0f } )
            {
                RAY ray;
                ray.Init( SFVEC3F( 0, 0, -dz ), SFVEC3F( dx, dy, dz ) );
                HITINFO hit{};
                hit.m_tHit = FLT_MAX;
                BOOST_REQUIRE( tree.Intersect( ray, hit ) );
                BOOST_CHECK_EQUAL( hit.pHitObject, first );
                BOOST_CHECK_EQUAL( hit.m_tHit, 1.0f );
                HITINFO hinted{};
                hinted.m_tHit = FLT_MAX;
                BOOST_REQUIRE( tree.Intersect( ray, hinted, hit.m_acc_node_info ) );
                BOOST_CHECK_EQUAL( hinted.pHitObject, first );
                BOOST_CHECK_EQUAL( tree.IntersectP( ray, NextFloatUp( 1.0f ) ),
                                   first->GetMaterial()->GetCastShadows() );
                BOOST_CHECK( !tree.IntersectP( ray, 1.0f ) );
            }
        }
    }
}


BOOST_AUTO_TEST_CASE( RaySlopeTraversalMatchesScalar )
{
    std::mt19937 rng( 72379 );
    std::uniform_real_distribution<float> sample( -10.0f, 10.0f );

    for( int i = 0; i < 100000; ++i )
    {
        SFVEC3F a( sample( rng ), sample( rng ), sample( rng ) );
        SFVEC3F b( sample( rng ), sample( rng ), sample( rng ) );
        BBOX_3D box( glm::min( a, b ), glm::max( a, b ) );
        SFVEC3F origin( sample( rng ), sample( rng ), sample( rng ) );
        SFVEC3F dir( sample( rng ), sample( rng ), sample( rng ) );

        if( i % 4 == 0 )
            origin = a;

        if( i % 5 == 0 )
            dir[i % 3] = 0.0f;

        if( i % 7 == 0 )
            dir[( i + 1 ) % 3] = -0.0f;

        RAY ray;
        ray.Init( origin, dir );
        float t = 0;
        bool hit = box.Intersect( ray, &t );
        BVH_RAY_TEST test( ray );

        for( float limit : { 0.0f, sample( rng ), t, std::nextafter( t, FLT_MAX ), FLT_MAX } )
        {
            if( test.intersects( box, limit ) != ( hit && t < limit ) )
                BOOST_FAIL( "Ray-box test changed at iteration " << i );
        }
    }
}


BOOST_AUTO_TEST_CASE( RaySampleSequenceDependsOnTile )
{
    SeedRaytracingSamples( 8, 16 );
    const float first = Fast_RandFloat();
    const int second = Fast_rand();
    SeedRaytracingSamples( 16, 8 );
    BOOST_CHECK_NE( first, Fast_RandFloat() );
    SeedRaytracingSamples( 8, 16 );
    BOOST_CHECK_EQUAL( first, Fast_RandFloat() );
    BOOST_CHECK_EQUAL( second, Fast_rand() );
}


BOOST_AUTO_TEST_SUITE_END()
