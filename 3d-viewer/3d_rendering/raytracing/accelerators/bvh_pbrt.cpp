/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2015-2016 Mario Luzeiro <mrluzeiro@ua.pt>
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
 * @file  bvh_pbrt.cpp
 * @brief This BVH implementation is based on the source code implementation
 * from the book "Physically Based Rendering" (v2 and v3)
 *
 * Adaptions performed for KiCad:
 *  - Types and class types adapted to KiCad project
 *  - Convert some source to build in the C++ specification of KiCad
 *  - Code style to match KiCad
 *  - Asserts converted
 *  - Use compare functions/structures for std::partition and std::nth_element
 *
 * The original source code has the following license:
 *
 * "pbrt source code is Copyright(c) 1998-2015
 *                      Matt Pharr, Greg Humphreys, and Wenzel Jakob.
 *
 *  This file is part of pbrt.
 *
 *  Redistribution and use in source and binary forms, with or without
 *  modification, are permitted provided that the following conditions are
 *  met:
 *
 *  - Redistributions of source code must retain the above copyright
 *    notice, this list of conditions and the following disclaimer.
 *
 *  - Redistributions in binary form must reproduce the above copyright
 *    notice, this list of conditions and the following disclaimer in the
 *    documentation and/or other materials provided with the distribution.
 *
 *  THIS SOFTWARE IS PROVIDED BY THE COPYRIGHT HOLDERS AND CONTRIBUTORS "AS
 *  IS" AND ANY EXPRESS OR IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED
 *  TO, THE IMPLIED WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A
 *  PARTICULAR PURPOSE ARE DISCLAIMED. IN NO EVENT SHALL THE COPYRIGHT
 *  HOLDER OR CONTRIBUTORS BE LIABLE FOR ANY DIRECT, INDIRECT, INCIDENTAL,
 *  SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT NOT
 *  LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
 *  DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
 *  THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
 *  (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE
 *  OF THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE."
 *
 */

#include "bvh_pbrt.h"
#include "bvh_ray_test.h"
#include "../shapes3D/layer_item_3d.h"
#include "../shapes3D/round_segment_3d.h"
#include "../shapes3D/plane_3d.h"
#include "../shapes3D/cylinder_3d.h"

#if defined( __x86_64__ ) && ( defined( __GNUC__ ) || defined( __clang__ ) ) && !defined( _MSC_VER )
#include <immintrin.h>
#define KICAD_BVH8
#define BVH_AVX2 __attribute__((target("avx2")))
#endif

#include "../../../3d_fastmath.h"
#include <macros.h>
#include <thread_pool.h>

#include <boost/range/algorithm/nth_element.hpp>
#include <boost/range/algorithm/partition.hpp>
#include <bit>
#include <cstdlib>
#include <vector>

#include <stack>
#include <wx/debug.h>

#ifdef PRINT_STATISTICS_3D_VIEWER
#include <stdio.h>
#endif

// BVHAccel Local Declarations
struct BVHPrimitiveInfo
{
    BVHPrimitiveInfo()
    {
        primitiveNumber = 0;
        bounds.Reset();
        centroid = SFVEC3F( 0.0f );
    }

    BVHPrimitiveInfo( int aPrimitiveNumber, const BBOX_3D& aBounds ) :
        primitiveNumber( aPrimitiveNumber ),
        bounds( aBounds ),
        centroid( .5f * aBounds.Min() + .5f * aBounds.Max() ) {}

    int     primitiveNumber;
    BBOX_3D bounds;
    SFVEC3F centroid;
};


struct BVHBuildNode
{
    // BVHBuildNode Public Methods
    void InitLeaf( int first, int n, const BBOX_3D& b)
    {
        firstPrimOffset = first;
        nPrimitives = n;
        bounds = b;
        children[0] = children[1] = nullptr;
    }

    void InitInterior( int axis, BVHBuildNode* c0, BVHBuildNode* c1 )
    {
        children[0] = c0;
        children[1] = c1;
        bounds.Set( c0->bounds );
        bounds.Union( c1->bounds );
        splitAxis = axis;
        nPrimitives = 0;
    }

    BBOX_3D bounds;
    BVHBuildNode* children[2];
    int splitAxis, firstPrimOffset, nPrimitives;
};


struct MortonPrimitive
{
    int primitiveIndex;
    uint32_t mortonCode;
};


struct LBVHTreelet
{
    int startIndex, numPrimitives;
    BVHBuildNode *buildNodes;
};


// BVHAccel Utility Functions
inline uint32_t LeftShift3( uint32_t x )
{
    wxASSERT( x <= (1 << 10) );

    if( x == ( 1 << 10 ) )
        --x;

    x = ( x | ( x << 16 ) ) & 0b00000011000000000000000011111111;
    // x = ---- --98 ---- ---- ---- ---- 7654 3210
    x = ( x | ( x << 8 ) ) & 0b00000011000000001111000000001111;
    // x = ---- --98 ---- ---- 7654 ---- ---- 3210
    x = ( x | ( x << 4 ) ) & 0b00000011000011000011000011000011;
    // x = ---- --98 ---- 76-- --54 ---- 32-- --10
    x = ( x | ( x << 2 ) ) & 0b00001001001001001001001001001001;
    // x = ---- 9--8 --7- -6-- 5--4 --3- -2-- 1--0

    return x;
}


inline uint32_t EncodeMorton3( const SFVEC3F& v )
{
    wxASSERT( v.x >= 0 && v.x <= ( 1 << 10 ) );
    wxASSERT( v.y >= 0 && v.y <= ( 1 << 10 ) );
    wxASSERT( v.z >= 0 && v.z <= ( 1 << 10 ) );

    return ( LeftShift3( v.z ) << 2 ) | ( LeftShift3( v.y ) << 1 ) | LeftShift3( v.x );
}


static void RadixSort( std::vector<MortonPrimitive>* v )
{
    std::vector<MortonPrimitive> tempVector( v->size() );

    const int bitsPerPass = 6;
    const int nBits = 30;

    wxASSERT( ( nBits % bitsPerPass ) == 0 );

    const int nPasses = nBits / bitsPerPass;

    for( int pass = 0; pass < nPasses; ++pass )
    {
        // Perform one pass of radix sort, sorting _bitsPerPass_ bits
        const int lowBit = pass * bitsPerPass;

        // Set in and out vector pointers for radix sort pass
        std::vector<MortonPrimitive>& in = ( pass & 1 ) ? tempVector : *v;
        std::vector<MortonPrimitive>& out = ( pass & 1 ) ? *v : tempVector;

        // Count number of zero bits in array for current radix sort bit
        const int nBuckets = 1 << bitsPerPass;
        int bucketCount[nBuckets] = {0};
        const int bitMask = ( 1 << bitsPerPass ) - 1;

        for( uint32_t i = 0; i < in.size(); ++i )
        {
            const MortonPrimitive &mp = in[i];
            int bucket = ( mp.mortonCode >> lowBit ) & bitMask;

            wxASSERT( ( bucket >= 0 ) && ( bucket < nBuckets ) );

            ++bucketCount[bucket];
        }

        // Compute starting index in output array for each bucket
        int startIndex[nBuckets];
        startIndex[0] = 0;

        for( int i = 1; i < nBuckets; ++i )
            startIndex[i] = startIndex[i - 1] + bucketCount[i - 1];

        // Store sorted values in output array
        for( uint32_t i = 0; i < in.size(); ++i )
        {
            const MortonPrimitive& mp = in[i];
            int bucket = (mp.mortonCode >> lowBit) & bitMask;
            out[startIndex[bucket]++] = mp;
        }
    }

    // Copy final result from _tempVector_, if needed
    if( nPasses & 1 )
        std::swap( *v, tempVector );
}


BVH_PBRT::BVH_PBRT( const CONTAINER_3D_BASE& aObjectContainer, int aMaxPrimsInNode,
                    SPLITMETHOD aSplitMethod ) :
    m_maxPrimsInNode( std::min( 255, aMaxPrimsInNode ) ),
    m_splitMethod( aSplitMethod )
{
    if( aObjectContainer.GetList().empty() )
    {
        m_nodes = nullptr;

        return;
    }

    // Packet frustum culling and neighbour probes are sensitive to leaf
    // grouping. Build a separate SAH index for individual rays, translating
    // its winners back to the packet tree by original primitive number.
    if( aSplitMethod == SPLITMETHOD::MIDDLE && aObjectContainer.GetList().size() >= 256 )
    {
        ParallelForIdle( 2, [&]( int aIndex )
        {
            if( aIndex == 0 )
                build( aObjectContainer );
            else
                m_secondary = std::make_unique<BVH_PBRT>( aObjectContainer, 1, SPLITMETHOD::SAH );
        } );

        m_packetLeaf.resize( m_primitives.size() );

        for( int i = 0; i < m_nodeCount; ++i )
        {
            for( int j = 0; j < m_nodes[i].nPrimitives; ++j )
                m_packetLeaf[m_original[m_nodes[i].primitivesOffset + j]] = i;
        }
    }
    else
    {
        build( aObjectContainer );
    }
}


void BVH_PBRT::build( const CONTAINER_3D_BASE& aObjectContainer )
{
    // Initialize the indexes of ray packet for partition traversal
    for( unsigned int i = 0; i < RAYPACKET_RAYS_PER_PACKET; ++i )
    {
        m_I[i] = i;
    }

    // Convert the objects list to vector of objects
    aObjectContainer.ConvertTo( m_primitives );

    wxASSERT( aObjectContainer.GetList().size() == m_primitives.size() );

    // Initialize _primitiveInfo_ array for primitives
    std::vector<BVHPrimitiveInfo> primitiveInfo( m_primitives.size() );

    for( size_t i = 0; i < m_primitives.size(); ++i )
    {
        wxASSERT( m_primitives[i]->GetBBox().IsInitialized() );

        primitiveInfo[i] = BVHPrimitiveInfo( i, m_primitives[i]->GetBBox() );
    }

    // Build BVH tree for primitives using _primitiveInfo_
    int totalNodes = 0;

    std::vector<const OBJECT_3D*> orderedPrims;
    BVHBuildNode* root;
    std::vector<BVHBuildNode> buildNodes;
    m_original.resize( m_primitives.size() );

    if( m_splitMethod == SPLITMETHOD::HLBVH )
    {
        root = HLBVHBuild( primitiveInfo, &totalNodes, orderedPrims );
    }
    else
    {
        // Assign disjoint ranges before partitioning. A binary subtree with N
        // nonempty leaves needs at most 2N-1 nodes, independent of its shape.
        buildNodes.resize( 2 * m_primitives.size() - 1 );
        root = buildNodes.data();
        totalNodes = recursiveBuild( primitiveInfo, 0, m_primitives.size(), root );
        orderedPrims.resize( m_primitives.size() );

        for( size_t i = 0; i < m_primitives.size(); ++i )
        {
            m_original[i] = primitiveInfo[i].primitiveNumber;
            orderedPrims[i] = m_primitives[m_original[i]];
        }
    }

    wxASSERT( m_primitives.size() == orderedPrims.size() );
    m_primitives.swap( orderedPrims );

#ifndef KPERF_SCALAR_BVH
    // The statistics tags are not unique (cones share the cylinder tag).
    // Save the exact dynamic type once, including for derived shapes.
    m_types.reserve( m_primitives.size() );

    for( const OBJECT_3D* object : m_primitives )
    {
        const auto& type = typeid( *object );
        m_types.push_back( type == typeid( LAYER_ITEM ) ? LEAF_TYPE::LAYER :
                           type == typeid( ROUND_SEGMENT ) ? LEAF_TYPE::SEGMENT :
                           type == typeid( XY_PLANE ) ? LEAF_TYPE::PLANE :
                           type == typeid( CYLINDER ) ? LEAF_TYPE::CYLINDER : LEAF_TYPE::OTHER );
    }
#endif

    // Compute representation of depth-first traversal of BVH tree
    m_nodes = static_cast<LinearBVHNode*>( malloc( sizeof( LinearBVHNode ) * totalNodes ) );
    m_nodesToFree.push_back( m_nodes );

    uint32_t offset = 0;

    flattenBVHTree( root, &offset );

    wxASSERT( offset == (unsigned int)totalNodes );
    m_nodeCount = totalNodes;
#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
    if( totalNodes > 1 && m_splitMethod == SPLITMETHOD::SAH )
    {
#ifdef KICAD_BVH8
        if( __builtin_cpu_supports( "avx2" ) )
        {
            m_octets.reserve( totalNodes / 8 );
            collapse( 0, 0, m_octets );
        }
        else
#endif
        {
            m_quads.reserve( totalNodes / 4 );
            collapse( 0, 0, m_quads );
        }
    }
#endif
}


BVH_PBRT::~BVH_PBRT()
{
    if( !m_nodesToFree.empty() )
    {
        for( std::list<void *>::iterator ii = m_nodesToFree.begin(); ii != m_nodesToFree.end();
             ++ii )
        {
            free( *ii );
            *ii = nullptr;
        }
    }

    m_nodesToFree.clear();
}


struct ComparePoints
{
    explicit ComparePoints( int d ) { dim = d; }

    int dim;

    bool operator()( const BVHPrimitiveInfo& a, const BVHPrimitiveInfo& b ) const
    {
        return a.centroid[dim] < b.centroid[dim];
    }
};


struct CompareToMid
{
    explicit CompareToMid( int d, float m ) { dim = d; mid = m; }

    int dim;
    float mid;

    bool operator()( const BVHPrimitiveInfo& a ) const
    {
        return a.centroid[dim] < mid;
    }
};


struct CompareToBucket
{
    CompareToBucket( int split, int num, int d, const BBOX_3D& b )
        : centroidBounds( b )
    {
        splitBucket = split;
        nBuckets = num;
        dim = d;
    }

    bool operator()( const BVHPrimitiveInfo& p ) const;

    int splitBucket, nBuckets, dim;

    const BBOX_3D& centroidBounds;
};


bool CompareToBucket::operator()( const BVHPrimitiveInfo& p ) const
{
    const float centroid = p.centroid[dim];

    int b = nBuckets *
            // Computes the offset (0.0 - 1.0) for one axis
            ( ( centroid - centroidBounds.Min()[dim] ) /
              ( centroidBounds.Max()[dim] - centroidBounds.Min()[dim] ) );

    if( b == nBuckets )
        b = nBuckets - 1;

    wxASSERT( ( b >= 0 ) && ( b < nBuckets ) );

    return b <= splitBucket;
}


struct HLBVH_SAH_Evaluator
{
    HLBVH_SAH_Evaluator( int split, int num, int d, const BBOX_3D& b )
        : centroidBounds(b)
    {
        minCostSplitBucket = split;
        nBuckets = num; dim = d;
    }

    bool operator()( const BVHBuildNode* node ) const;

    int minCostSplitBucket, nBuckets, dim;
    const BBOX_3D& centroidBounds;
};


bool HLBVH_SAH_Evaluator::operator()( const BVHBuildNode* node ) const
{
    const float centroid = node->bounds.GetCenter( dim );

    int b = nBuckets *
            // Computes the offset (0.0 - 1.0) for one axis
            ( ( centroid - centroidBounds.Min()[dim] ) /
              ( centroidBounds.Max()[dim] - centroidBounds.Min()[dim] ) );

    if( b == nBuckets )
        b = nBuckets - 1;

    wxASSERT( b >= 0 && b < nBuckets );

    return b <= minCostSplitBucket;
}


struct BucketInfo
{
    int count;
    BBOX_3D bounds;
};


int BVH_PBRT::recursiveBuild( std::vector<BVHPrimitiveInfo>& primitiveInfo,
                              int start, int end, BVHBuildNode* node )
{
    wxASSERT( start >= 0 );
    wxASSERT( end   >= 0 );
    wxASSERT( start != end );
    wxASSERT( start < end );
    wxASSERT( start <= (int)primitiveInfo.size() );
    wxASSERT( end   <= (int)primitiveInfo.size() );

    // Compute bounds of all primitives in BVH node
    BBOX_3D bounds;
    bounds.Reset();

    for( int i = start; i < end; ++i )
        bounds.Union( primitiveInfo[i].bounds );

    int nPrimitives = end - start;

    if( nPrimitives == 1 )
    {
        node->InitLeaf( start, nPrimitives, bounds );
    }
    else
    {
        // Compute bound of primitive centroids, choose split dimension _dim_
        BBOX_3D centroidBounds;
        centroidBounds.Reset();

        for( int i = start; i < end; ++i )
            centroidBounds.Union( primitiveInfo[i].centroid );

        const int dim = centroidBounds.MaxDimension();

        // Partition primitives into two sets and build children
        int mid = (start + end) / 2;

        if( fabs( centroidBounds.Max()[dim] -
                  centroidBounds.Min()[dim] ) < (FLT_EPSILON + FLT_EPSILON) )
        {
            node->InitLeaf( start, nPrimitives, bounds );
        }
        else
        {
            // Partition primitives based on _splitMethod_
            switch( m_splitMethod )
            {
            case SPLITMETHOD::MIDDLE:
            {
                // Partition primitives through node's midpoint
                float pmid = centroidBounds.GetCenter( dim );

                BVHPrimitiveInfo *midPtr = std::partition( &primitiveInfo[start],
                                                           &primitiveInfo[end - 1] + 1,
                                                           CompareToMid( dim, pmid ) );
                mid = midPtr - &primitiveInfo[0];

                wxASSERT( ( mid >= start ) && ( mid <= end ) );

                if( ( mid != start ) && ( mid != end ) )
                    break;
            }

            // Intentionally fall through to SPLITMETHOD::EQUAL_COUNTS since prims
            // with large overlapping bounding boxes may fail to partition
            KI_FALLTHROUGH;

            case SPLITMETHOD::EQUALCOUNTS:
            {
                // Partition primitives into equally-sized subsets
                mid = ( start + end ) / 2;

                std::nth_element( &primitiveInfo[start], &primitiveInfo[mid],
                                  &primitiveInfo[end - 1] + 1, ComparePoints( dim ) );

                break;
            }

            case SPLITMETHOD::SAH:
            default:
            {
                // Partition primitives using approximate SAH
                if( nPrimitives <= 2 )
                {
                    // Partition primitives into equally-sized subsets
                    mid = ( start + end ) / 2;

                    std::nth_element( &primitiveInfo[start], &primitiveInfo[mid],
                                      &primitiveInfo[end - 1] + 1, ComparePoints( dim ) );
                }
                else
                {
                    // Allocate _BucketInfo_ for SAH partition buckets
                    const int nBuckets = 12;

                    BucketInfo buckets[nBuckets];

                    for( int i = 0; i < nBuckets; ++i )
                    {
                        buckets[i].count = 0;
                        buckets[i].bounds.Reset();
                    }

                    // Initialize _BucketInfo_ for SAH partition buckets
                    for( int i = start; i < end; ++i )
                    {
                        int b = nBuckets *
                                centroidBounds.Offset( primitiveInfo[i].centroid )[dim];

                        if( b == nBuckets )
                            b = nBuckets - 1;

                        wxASSERT( b >= 0 && b < nBuckets );

                        buckets[b].count++;
                        buckets[b].bounds.Union( primitiveInfo[i].bounds );
                    }

                    // Accumulate both sides once. The first and last buckets
                    // contain the two extrema of the centroid range.
                    float cost[nBuckets - 1];
                    BBOX_3D side;
                    side.Reset();
                    int count = 0;

                    for( int i = 0; i < nBuckets - 1; ++i )
                    {
                        if( buckets[i].count )
                        {
                            count += buckets[i].count;
                            side.Union( buckets[i].bounds );
                        }

                        cost[i] = count * side.SurfaceArea();
                    }

                    side.Reset();
                    count = 0;

                    for( int i = nBuckets - 1; i > 0; --i )
                    {
                        if( buckets[i].count )
                        {
                            count += buckets[i].count;
                            side.Union( buckets[i].bounds );
                        }

                        cost[i - 1] = 1.0f + ( cost[i - 1] + count * side.SurfaceArea() )
                                              / bounds.SurfaceArea();
                    }

                    // Find bucket to split at that minimizes SAH metric
                    float minCost = cost[0];
                    int minCostSplitBucket = 0;

                    for( int i = 1; i < ( nBuckets - 1 ); ++i )
                    {
                        if( cost[i] < minCost )
                        {
                            minCost = cost[i];
                            minCostSplitBucket = i;
                        }
                    }

                    // Either create leaf or split primitives at selected SAH bucket
                    if( ( nPrimitives > m_maxPrimsInNode ) || ( minCost < (float) nPrimitives ) )
                    {
                        BVHPrimitiveInfo *pmid =
                            std::partition( &primitiveInfo[start], &primitiveInfo[end - 1] + 1,
                                            CompareToBucket( minCostSplitBucket, nBuckets,
                                                             dim, centroidBounds ) );
                        mid = pmid - &primitiveInfo[0];

                        wxASSERT( ( mid >= start ) && ( mid <= end ) );
                    }
                    else
                    {
                        node->InitLeaf( start, nPrimitives, bounds );

                        return 1;
                    }
                }
                break;
            }
            }

            BVHBuildNode* left = node + 1;
            BVHBuildNode* right = node + 2 * ( mid - start );
            int sizes[2];

            auto build = [&]( int aRight )
            {
                sizes[aRight] = aRight ? recursiveBuild( primitiveInfo, mid, end, right )
                                       : recursiveBuild( primitiveInfo, start, mid, left );
            };

            if( std::min( mid - start, end - mid ) >= 4096 )
                ParallelForIdle( 2, build );
            else
            {
                build( 0 );
                build( 1 );
            }

            node->InitInterior( dim, left, right );
            return 1 + sizes[0] + sizes[1];
        }
    }

    return 1;
}


BVHBuildNode *BVH_PBRT::HLBVHBuild( const std::vector<BVHPrimitiveInfo>& primitiveInfo,
                                    int* totalNodes, std::vector<const OBJECT_3D*>& orderedPrims )
{
    // Compute bounding box of all primitive centroids
    BBOX_3D bounds;
    bounds.Reset();

    for( unsigned int i = 0; i < primitiveInfo.size(); ++i )
        bounds.Union( primitiveInfo[i].centroid );

    // Compute Morton indices of primitives
    std::vector<MortonPrimitive> mortonPrims( primitiveInfo.size() );

    for( int i = 0; i < (int)primitiveInfo.size(); ++i )
    {
        // Initialize _mortonPrims[i]_ for _i_th primitive
        const int mortonBits  = 10;
        const int mortonScale = 1 << mortonBits;

        wxASSERT( primitiveInfo[i].primitiveNumber < (int)primitiveInfo.size() );

        mortonPrims[i].primitiveIndex = primitiveInfo[i].primitiveNumber;

        const SFVEC3F centroidOffset = bounds.Offset( primitiveInfo[i].centroid );

        wxASSERT( ( centroidOffset.x >= 0.0f ) && ( centroidOffset.x <= 1.0f ) );
        wxASSERT( ( centroidOffset.y >= 0.0f ) && ( centroidOffset.y <= 1.0f ) );
        wxASSERT( ( centroidOffset.z >= 0.0f ) && ( centroidOffset.z <= 1.0f ) );

        mortonPrims[i].mortonCode = EncodeMorton3( centroidOffset * SFVEC3F( (float)mortonScale ) );
    }

    // Radix sort primitive Morton indices
    RadixSort( &mortonPrims );

    // Create LBVH treelets at bottom of BVH

    // Find intervals of primitives for each treelet
    std::vector<LBVHTreelet> treeletsToBuild;

    for( int start = 0, end = 1; end <= (int)mortonPrims.size(); ++end )
    {
        const uint32_t mask = 0b00111111111111000000000000000000;

        if( ( end == (int) mortonPrims.size() )
          || ( ( mortonPrims[start].mortonCode & mask )
               != ( mortonPrims[end].mortonCode & mask ) ) )
        {
            // Add entry to _treeletsToBuild_ for this treelet
            const int numPrimitives = end - start;
            const int maxBVHNodes = 2 * numPrimitives;

            // !TODO: implement a memory arena
            BVHBuildNode *nodes = static_cast<BVHBuildNode *>( malloc( maxBVHNodes *
                                                                       sizeof( BVHBuildNode ) ) );

            m_nodesToFree.push_back( nodes );

            for( int i = 0; i < maxBVHNodes; ++i )
            {
                nodes[i].bounds.Reset();
                nodes[i].firstPrimOffset = 0;
                nodes[i].nPrimitives = 0;
                nodes[i].splitAxis = 0;
                nodes[i].children[0] = nullptr;
                nodes[i].children[1] = nullptr;
            }

            LBVHTreelet tmpTreelet;

            tmpTreelet.startIndex = start;
            tmpTreelet.numPrimitives = numPrimitives;
            tmpTreelet.buildNodes = nodes;

            treeletsToBuild.push_back( tmpTreelet );

            start = end;
        }
    }

    // Create LBVHs for treelets in parallel
    int atomicTotal = 0;
    int orderedPrimsOffset = 0;

    orderedPrims.resize( m_primitives.size() );

    for( int index = 0; index < (int)treeletsToBuild.size(); ++index )
    {
        // Generate _index_th LBVH treelet
        int nodesCreated = 0;
        const int firstBit = 29 - 12;

        LBVHTreelet &tr = treeletsToBuild[index];

        wxASSERT( tr.startIndex < (int)mortonPrims.size() );

        tr.buildNodes = emitLBVH( tr.buildNodes, primitiveInfo, &mortonPrims[tr.startIndex],
                                  tr.numPrimitives, &nodesCreated, orderedPrims,
                                  &orderedPrimsOffset, firstBit );

        atomicTotal += nodesCreated;
    }

    *totalNodes = atomicTotal;

    // Initialize _finishedTreelets_ with treelet root node pointers
    std::vector<BVHBuildNode *> finishedTreelets;
    finishedTreelets.reserve( treeletsToBuild.size() );

    for( int index = 0; index < (int)treeletsToBuild.size(); ++index )
        finishedTreelets.push_back( treeletsToBuild[index].buildNodes );

    // Create and return SAH BVH from LBVH treelets
    return buildUpperSAH( finishedTreelets, 0, finishedTreelets.size(), totalNodes );
}


BVHBuildNode *BVH_PBRT::emitLBVH( BVHBuildNode* &buildNodes, const std::vector<BVHPrimitiveInfo>& primitiveInfo,
                                  MortonPrimitive* mortonPrims, int nPrimitives, int* totalNodes,
                                  std::vector<const OBJECT_3D*>& orderedPrims, int *orderedPrimsOffset, int bit )
{
    wxASSERT( nPrimitives > 0 );
    wxCHECK( totalNodes != nullptr, nullptr );
    wxCHECK( orderedPrimsOffset != nullptr, nullptr );
    wxASSERT( nPrimitives > 0 );
    wxCHECK( mortonPrims != nullptr, nullptr );

    if( ( bit == -1 ) || ( nPrimitives < m_maxPrimsInNode ) )
    {
        // Create and return leaf node of LBVH treelet
        (*totalNodes)++;

        BVHBuildNode *node = buildNodes++;
        BBOX_3D bounds;
        bounds.Reset();

        int firstPrimOffset = *orderedPrimsOffset;
        *orderedPrimsOffset += nPrimitives;

        wxASSERT( ( firstPrimOffset + ( nPrimitives - 1 ) ) < (int) orderedPrims.size() );

        for( int i = 0; i < nPrimitives; ++i )
        {
            const int primitiveIndex = mortonPrims[i].primitiveIndex;

            wxASSERT( primitiveIndex < (int)m_primitives.size() );

            m_original[firstPrimOffset + i] = primitiveIndex;
            orderedPrims[firstPrimOffset + i] = m_primitives[primitiveIndex];
            bounds.Union( primitiveInfo[primitiveIndex].bounds );
        }

        node->InitLeaf( firstPrimOffset, nPrimitives, bounds );

        return node;
    }
    else
    {
        int mask = 1 << bit;

        // Advance to next subtree level if there's no LBVH split for this bit
        if( ( mortonPrims[0].mortonCode & mask ) ==
            ( mortonPrims[nPrimitives - 1].mortonCode & mask ) )
            return emitLBVH( buildNodes, primitiveInfo, mortonPrims, nPrimitives, totalNodes,
                             orderedPrims, orderedPrimsOffset, bit - 1 );

        // Find LBVH split point for this dimension
        int searchStart = 0;
        int searchEnd = nPrimitives - 1;

        while( searchStart + 1 != searchEnd )
        {
            wxASSERT( searchStart != searchEnd );

            const int mid = ( searchStart + searchEnd ) / 2;

            if( ( mortonPrims[searchStart].mortonCode & mask ) ==
                ( mortonPrims[mid].mortonCode & mask ) )
                searchStart = mid;
            else
            {
                wxASSERT( ( mortonPrims[mid].mortonCode & mask ) ==
                          ( mortonPrims[searchEnd].mortonCode & mask ) );
                searchEnd = mid;
            }
        }

        const int splitOffset = searchEnd;

        wxASSERT( splitOffset <= ( nPrimitives - 1 ) );
        wxASSERT( ( mortonPrims[splitOffset - 1].mortonCode & mask )
                  != ( mortonPrims[splitOffset].mortonCode & mask ) );

        // Create and return interior LBVH node
        (*totalNodes)++;

        BVHBuildNode *node = buildNodes++;
        BVHBuildNode *lbvh[2];

       lbvh[0] = emitLBVH( buildNodes, primitiveInfo, mortonPrims, splitOffset,
                           totalNodes, orderedPrims, orderedPrimsOffset, bit - 1 );

       lbvh[1] = emitLBVH( buildNodes, primitiveInfo, &mortonPrims[splitOffset],
                           nPrimitives - splitOffset, totalNodes, orderedPrims,
                           orderedPrimsOffset, bit - 1 );

        const int axis = bit % 3;

        node->InitInterior( axis, lbvh[0], lbvh[1] );

        return node;
    }
}


BVHBuildNode *BVH_PBRT::buildUpperSAH( std::vector<BVHBuildNode*>& treeletRoots, int start,
                                       int end, int* totalNodes )
{
    wxCHECK( totalNodes != nullptr, nullptr );
    wxASSERT( start < end );
    wxASSERT( end <= (int)treeletRoots.size() );

    int nNodes = end - start;

    if( nNodes == 1 )
        return treeletRoots[start];

    (*totalNodes)++;

    BVHBuildNode* node = static_cast<BVHBuildNode*>( malloc( sizeof( BVHBuildNode ) ) );

    m_nodesToFree.push_back( node );

    node->bounds.Reset();
    node->firstPrimOffset = 0;
    node->nPrimitives = 0;
    node->splitAxis = 0;
    node->children[0] = nullptr;
    node->children[1] = nullptr;

    // Compute bounds of all nodes under this HLBVH node
    BBOX_3D bounds;
    bounds.Reset();

    for( int i = start; i < end; ++i )
        bounds.Union( treeletRoots[i]->bounds );

    // Compute bound of HLBVH node centroids, choose split dimension _dim_
    BBOX_3D centroidBounds;
    centroidBounds.Reset();

    for( int i = start; i < end; ++i )
    {
        SFVEC3F centroid = ( treeletRoots[i]->bounds.Min() + treeletRoots[i]->bounds.Max() ) * 0.5f;

        centroidBounds.Union( centroid );
    }

    const int dim = centroidBounds.MaxDimension();

    // FIXME: if this hits, what do we need to do?
    // Make sure the SAH split below does something... ?
    wxASSERT( centroidBounds.Max()[dim] != centroidBounds.Min()[dim] );

    // Allocate _BucketInfo_ for SAH partition buckets
    const int nBuckets = 12;

    BucketInfo buckets[nBuckets];

    for( int i = 0; i < nBuckets; ++i )
    {
        buckets[i].count = 0;
        buckets[i].bounds.Reset();
    }

    // Initialize _BucketInfo_ for HLBVH SAH partition buckets
    for( int i = start; i < end; ++i )
    {
        const float centroid = ( treeletRoots[i]->bounds.Min()[dim] +
                                 treeletRoots[i]->bounds.Max()[dim] ) * 0.5f;
        int b = nBuckets * ( ( centroid - centroidBounds.Min()[dim] )
                           / ( centroidBounds.Max()[dim] - centroidBounds.Min()[dim] ) );

        if( b == nBuckets )
            b = nBuckets - 1;

        wxASSERT( ( b >= 0 ) && ( b < nBuckets ) );

        buckets[b].count++;
        buckets[b].bounds.Union( treeletRoots[i]->bounds );
    }

    // Compute costs for splitting after each bucket
    float cost[nBuckets - 1];

    for( int i = 0; i < nBuckets - 1; ++i )
    {
        BBOX_3D b0, b1;
        b0.Reset();
        b1.Reset();

        int count0 = 0, count1 = 0;

        for( int j = 0; j <= i; ++j )
        {
            if( buckets[j].count )
            {
                count0 += buckets[j].count;
                b0.Union( buckets[j].bounds );
            }
        }

        for( int j = i + 1; j < nBuckets; ++j )
        {
            if( buckets[j].count )
            {
                count1 += buckets[j].count;
                b1.Union( buckets[j].bounds );
            }
        }

        cost[i] = .125f + ( count0 * b0.SurfaceArea() + count1 * b1.SurfaceArea() ) /
                  bounds.SurfaceArea();
    }

    // Find bucket to split at that minimizes SAH metric
    float minCost = cost[0];
    int minCostSplitBucket = 0;

    for( int i = 1; i < nBuckets - 1; ++i )
    {
        if( cost[i] < minCost )
        {
            minCost = cost[i];
            minCostSplitBucket = i;
        }
    }

    // Split nodes and create interior HLBVH SAH node
    BVHBuildNode **pmid = std::partition( &treeletRoots[start], &treeletRoots[end - 1] + 1,
                                          HLBVH_SAH_Evaluator( minCostSplitBucket, nBuckets,
                                                               dim, centroidBounds ) );

    const int mid = pmid - &treeletRoots[0];

    wxASSERT( ( mid > start ) && ( mid < end ) );

    node->InitInterior( dim,
                        buildUpperSAH( treeletRoots, start, mid, totalNodes ),
                        buildUpperSAH( treeletRoots, mid,   end, totalNodes ) );

    return node;
}


int BVH_PBRT::flattenBVHTree( BVHBuildNode* node, uint32_t* offset )
{
    LinearBVHNode *linearNode = &m_nodes[*offset];

    linearNode->bounds = node->bounds;

    int myOffset = (*offset)++;

    if( node->nPrimitives > 0 )
    {
        wxASSERT( ( !node->children[0] ) && ( !node->children[1] ) );
        wxASSERT( node->nPrimitives < 65536 );

        linearNode->primitivesOffset = node->firstPrimOffset;
        linearNode->nPrimitives = node->nPrimitives;
    }
    else
    {
        // Create interior flattened BVH node
        linearNode->axis = node->splitAxis;
        linearNode->nPrimitives = 0;
        flattenBVHTree( node->children[0], offset );
        linearNode->secondChildOffset = flattenBVHTree( node->children[1], offset );
    }

    return myOffset;
}


#define MAX_TODOS 64

template<bool Shadow>
inline bool BVH_PBRT::hitLeaf( int aIndex, const RAY& aRay, HITINFO* aInfo, float aLimit ) const
{
    const OBJECT_3D* object = m_primitives[aIndex];

#ifndef KPERF_SCALAR_BVH
    auto hit = [&]<typename T>( const T* aObject )
    {
        if constexpr( Shadow )
            return aObject->T::IntersectP( aRay, aLimit );
        else
            return aObject->T::Intersect( aRay, *aInfo );
    };

    switch( m_types[aIndex] )
    {
    case LEAF_TYPE::LAYER:    return hit( static_cast<const LAYER_ITEM*>( object ) );
    case LEAF_TYPE::SEGMENT:  return hit( static_cast<const ROUND_SEGMENT*>( object ) );
    case LEAF_TYPE::PLANE:    return hit( static_cast<const XY_PLANE*>( object ) );
    case LEAF_TYPE::CYLINDER: return hit( static_cast<const CYLINDER*>( object ) );
    case LEAF_TYPE::OTHER:    break;
    }
#endif

    if constexpr( Shadow )
        return object->IntersectP( aRay, aLimit );
    else
        return object->Intersect( aRay, *aInfo );
}


bool BVH_PBRT::intersectPrimitive( int aIndex, const RAY& aRay, HITINFO& aInfo ) const
{
    unsigned id = m_original[aIndex];
    float limit = aInfo.m_tHit;

    // Primitives use a strict upper bound. Open it by one representable step
    // only for a potential winner of an exact tie with an existing hit.
    if( id < aInfo.m_primitiveIndex && aInfo.m_primitiveIndex != ~0U && limit < FLT_MAX )
        aInfo.m_tHit = NextFloatUp( limit );

    if( hitLeaf<false>( aIndex, aRay, &aInfo, limit ) )
    {
        aInfo.m_primitiveIndex = id;
        return true;
    }

    aInfo.m_tHit = limit;
    return false;
}



#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )

// Expand the largest remaining surface first. Keep the binary leaf identity
// for packet traversal and the neighbouring-pixel antialiasing probes.
template<int Width>
int BVH_PBRT::collapse( int aNode, int aPending, std::vector<WIDE<Width>>& aTree )
{
    if( m_nodes[aNode].nPrimitives )
        return ~aNode;

    int nodes[Width] = { aNode };
    int count = 1;

    while( count < Width )
    {
        int best = -1;
        float area = -1;

        for( int i = 0; i < count; ++i )
        {
            const auto& node = m_nodes[nodes[i]];

            if( !node.nPrimitives && node.bounds.SurfaceArea() > area )
            {
                best = i;
                area = node.bounds.SurfaceArea();
            }
        }

        if( best < 0 )
            break;

        nodes[count++] = m_nodes[nodes[best]].secondChildOffset;
        ++nodes[best];
    }

    int index = aTree.size();
    aTree.emplace_back();
    m_stackSize = std::max( m_stackSize, aPending + count );
    aTree[index].mask = ( 1 << count ) - 1;

    for( int i = 0; i < count; ++i )
    {
        const BBOX_3D& box = m_nodes[nodes[i]].bounds;

        for( int d = 0; d < 3; ++d )
        {
            aTree[index].bounds[d][0][i] = box.Min()[d];
            aTree[index].bounds[d][1][i] = box.Max()[d];
        }

        int child = collapse( nodes[i], aPending + count - 1, aTree );
        aTree[index].child[i] = child;
    }

    return index;
}


template<bool Shadow, int Width, typename Mask>
inline
#if defined( __GNUC__ )
__attribute__((always_inline))
#endif
bool BVH_PBRT::walk( const RAY& r, HITINFO* aInfo, float limit,
                     const std::vector<WIDE<Width>>& aTree, const Mask& aMask ) const
{
    // A hint holds an index only. Revalidate even the box and material in
    // the current tree, including on the first ray of a different scene.
    static thread_local int last = 0;

    if constexpr( Shadow )
    {
        if( last && last < m_nodeCount )
        {
            const LinearBVHNode& leaf = m_nodes[last];
            if( leaf.nPrimitives == 1 && BVH_RAY_TEST( r ).intersects( leaf.bounds, limit ) )
            {
                const auto* obj = m_primitives[leaf.primitivesOffset];
                if( obj->GetMaterial()->GetCastShadows()
                    && hitLeaf<true>( leaf.primitivesOffset, r, nullptr, limit ) )
                    return true;
            }
        }
    }

    struct VISIT { int node; float nearT; };
    VISIT todo[128];
    int top = 0;
    int index = 0;
    bool hit = false;

    for( ;; )
    {
        if( index >= 0 )
        {
            const auto& node = aTree[index];
            alignas( 32 ) float ts[Width];
            int mask = aMask( node, limit, ts );

            if( mask && !( mask & ( mask - 1 ) ) )
            {
                index = node.child[std::countr_zero( unsigned( mask ) )];
                continue;
            }

            int start = top;

            while( mask )
            {
                int lane = std::countr_zero( unsigned( mask ) );
                mask &= mask - 1;
                int pos = top++;

                while( pos > start && todo[pos - 1].nearT < ts[lane] )
                {
                    todo[pos] = todo[pos - 1];
                    --pos;
                }

                todo[pos] = { node.child[lane], ts[lane] };
            }
        }
        else
        {
            const auto& leaf = m_nodes[~index];

            for( int i = 0; i < leaf.nPrimitives; ++i )
            {
                int prim = leaf.primitivesOffset + i;
                if constexpr( Shadow )
                {
                    const auto* obj = m_primitives[prim];
                    if( obj->GetMaterial()->GetCastShadows()
                        && hitLeaf<true>( prim, r, nullptr, limit ) )
                    {
                        last = ~index;
                        return true;
                    }
                }
                else if( intersectPrimitive( prim, r, *aInfo ) )
                {
                    aInfo->m_acc_node_info = ~index;
                    limit = aInfo->m_tHit;
                    hit = true;
                }
            }
        }

        while( !Shadow && top && todo[top - 1].nearT > limit )
            --top;

        if( !top )
            return hit;

        index = todo[--top].node;
    }
}


template<bool Shadow>
bool BVH_PBRT::traverse( const RAY& r, HITINFO* aInfo, float limit ) const
{
    // Evaluate the six slope inequalities with the same rounding as the
    // scalar ray-box test. Each lane corresponds to a distinct child.
    unsigned sign[3];
    __m128 origin[3], inv[3], flip[3];

    for( int d = 0; d < 3; ++d )
    {
        sign[d] = r.m_dirIsNeg[d];
        origin[d] = _mm_set1_ps( r.m_Origin[d] );
        inv[d] = _mm_set1_ps( r.m_InvDir[d] );
        flip[d] = _mm_set1_ps( sign[d] ? -0.0f : 0.0f );
    }

    auto mask = [&]( const WIDE<4>& node, float bound, float* ts )
    {
        __m128 entry[3], exit[3], t[3];
        __m128 miss = _mm_setzero_ps();

        for( int d = 0; d < 3; ++d )
        {
            entry[d] = _mm_load_ps( node.bounds[d][sign[d]] );
            exit[d] = _mm_load_ps( node.bounds[d][1 - sign[d]] );
            t[d] = _mm_mul_ps( _mm_sub_ps( entry[d], origin[d] ), inv[d] );
            miss = _mm_or_ps( miss, _mm_cmpgt_ps( _mm_xor_ps( origin[d], flip[d] ),
                                                   _mm_xor_ps( exit[d], flip[d] ) ) );
        }

        auto slope = [&]( int d, int other, float m, float b )
        {
            __m128 v = _mm_mul_ps( _mm_set1_ps( m ), exit[other] );
            v = _mm_add_ps( _mm_sub_ps( v, entry[d] ), _mm_set1_ps( b ) );
            miss = _mm_or_ps( miss, _mm_cmplt_ps( _mm_xor_ps( v, flip[d] ), _mm_setzero_ps() ) );
        };

        slope( 0, 1, r.ibyj, r.c_yx );
        slope( 0, 2, r.ibyk, r.c_zx );
        slope( 1, 2, r.jbyk, r.c_zy );
        slope( 1, 0, r.jbyi, r.c_xy );
        slope( 2, 0, r.kbyi, r.c_xz );
        slope( 2, 1, r.kbyj, r.c_yz );

        __m128 dist = _mm_max_ps( t[2], _mm_max_ps( t[1], t[0] ) );
        __m128 near = Shadow ? _mm_cmplt_ps( dist, _mm_set1_ps( bound ) )
                             : _mm_cmple_ps( dist, _mm_set1_ps( bound ) );
        int bits = node.mask & _mm_movemask_ps( _mm_andnot_ps( miss, near ) );
        _mm_store_ps( ts, dist );

        return bits;
    };

    return walk<Shadow>( r, aInfo, limit, m_quads, mask );
}


#ifdef KICAD_BVH8
// Keep multiply and subtraction separately rounded, including on FMA CPUs.
template<bool Shadow>
BVH_AVX2 bool BVH_PBRT::traverse8( const RAY& r, HITINFO* aInfo, float limit ) const
{
    // Evaluate the six slope inequalities with the same rounding as the
    // scalar ray-box test. Each lane corresponds to a distinct child.
    unsigned sign[3];
    __m256 origin[3], inv[3], flip[3];

    for( int d = 0; d < 3; ++d )
    {
        sign[d] = r.m_dirIsNeg[d];
        origin[d] = _mm256_set1_ps( r.m_Origin[d] );
        inv[d] = _mm256_set1_ps( r.m_InvDir[d] );
        flip[d] = _mm256_set1_ps( sign[d] ? -0.0f : 0.0f );
    }

    auto mask = [&]( const WIDE<8>& node, float bound, float* ts ) BVH_AVX2
    {
        __m256 entry[3], exit[3], t[3];
        __m256 miss = _mm256_setzero_ps();

        for( int d = 0; d < 3; ++d )
        {
            entry[d] = _mm256_load_ps( node.bounds[d][sign[d]] );
            exit[d] = _mm256_load_ps( node.bounds[d][1 - sign[d]] );
            t[d] = _mm256_mul_ps( _mm256_sub_ps( entry[d], origin[d] ), inv[d] );
            miss = _mm256_or_ps( miss, _mm256_cmp_ps( _mm256_xor_ps( origin[d], flip[d] ),
                                                   _mm256_xor_ps( exit[d], flip[d] ), _CMP_GT_OQ ) );
        }

        auto slope = [&]( int d, int other, float m, float b ) BVH_AVX2
        {
            __m256 v = _mm256_mul_ps( _mm256_set1_ps( m ), exit[other] );
            v = _mm256_add_ps( _mm256_sub_ps( v, entry[d] ), _mm256_set1_ps( b ) );
            miss = _mm256_or_ps( miss, _mm256_cmp_ps( _mm256_xor_ps( v, flip[d] ), _mm256_setzero_ps(), _CMP_LT_OQ ) );
        };

        slope( 0, 1, r.ibyj, r.c_yx );
        slope( 0, 2, r.ibyk, r.c_zx );
        slope( 1, 2, r.jbyk, r.c_zy );
        slope( 1, 0, r.jbyi, r.c_xy );
        slope( 2, 0, r.kbyi, r.c_xz );
        slope( 2, 1, r.kbyj, r.c_yz );

        __m256 dist = _mm256_max_ps( t[2], _mm256_max_ps( t[1], t[0] ) );
        __m256 near = Shadow ? _mm256_cmp_ps( dist, _mm256_set1_ps( bound ), _CMP_LT_OQ )
                             : _mm256_cmp_ps( dist, _mm256_set1_ps( bound ), _CMP_LE_OQ );
        int bits = node.mask & _mm256_movemask_ps( _mm256_andnot_ps( miss, near ) );
        _mm256_store_ps( ts, dist );

        return bits;
    };

    return walk<Shadow>( r, aInfo, limit, m_octets, mask );
}

#endif
#endif


bool BVH_PBRT::Intersect( const RAY& aRay, HITINFO& aHitInfo ) const
{
    if( !m_nodes )
        return false;

    if( m_secondary )
    {
        if( !m_secondary->Intersect( aRay, aHitInfo ) )
            return false;

        aHitInfo.m_acc_node_info = m_packetLeaf[aHitInfo.m_primitiveIndex];
        return true;
    }

#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
    if( m_stackSize < 128 && aRay.m_Classification <= RAY_CLASSIFICATION::PPP )
    {
#ifdef KICAD_BVH8
        if( !m_octets.empty() )
            return traverse8<false>( aRay, &aHitInfo, aHitInfo.m_tHit );
#endif
        if( !m_quads.empty() )
            return traverse<false>( aRay, &aHitInfo, aHitInfo.m_tHit );
    }
#endif

    bool hit = false;

    // Follow ray through BVH nodes to find primitive intersections
    int todoOffset = 0, nodeNum = 0;
    int todo[MAX_TODOS];
    BVH_RAY_TEST test( aRay );

    while( true )
    {
        const LinearBVHNode *node = &m_nodes[nodeNum];

        wxASSERT( todoOffset < MAX_TODOS );

        if( test.intersects( node->bounds, NextFloatUp( aHitInfo.m_tHit ) ) )
        {
            if( node->nPrimitives > 0 )
            {
                // Intersect ray with primitives in leaf BVH node
                for( int i = 0; i < node->nPrimitives; ++i )
                {
                    if( intersectPrimitive( node->primitivesOffset + i, aRay, aHitInfo ) )
                    {
                        aHitInfo.m_acc_node_info = nodeNum;
                        hit = true;
                    }
                }
            }
            else
            {
                // Put far BVH node on _todo_ stack, advance to near node
                if( aRay.m_dirIsNeg[node->axis] )
                {
                    todo[todoOffset++] = nodeNum + 1;
                    nodeNum = node->secondChildOffset;
                }
                else
                {
                    todo[todoOffset++] = node->secondChildOffset;
                    nodeNum = nodeNum + 1;
                }

                continue;
            }
        }

        if( todoOffset == 0 )
            break;

        nodeNum = todo[--todoOffset];
    }

    return hit;
}


/// @todo This may be optimized
bool BVH_PBRT::Intersect( const RAY& aRay, HITINFO& aHitInfo, unsigned int aAccNodeInfo ) const
{
    if( !m_nodes )
        return false;

    bool hit = false;

    // Follow ray through BVH nodes to find primitive intersections
    int todoOffset = 0, nodeNum = aAccNodeInfo;
    int todo[MAX_TODOS];
    BVH_RAY_TEST test( aRay );

    while( true )
    {
        const LinearBVHNode *node = &m_nodes[nodeNum];

        wxASSERT( todoOffset < MAX_TODOS );

        if( test.intersects( node->bounds, NextFloatUp( aHitInfo.m_tHit ) ) )
        {
            if( node->nPrimitives > 0 )
            {
                // Intersect ray with primitives in leaf BVH node
                for( int i = 0; i < node->nPrimitives; ++i )
                {
                    if( intersectPrimitive( node->primitivesOffset + i, aRay, aHitInfo ) )
                    {
                        //aHitInfo.m_acc_node_info = nodeNum;
                        hit = true;
                    }
                }
            }
            else
            {
                // Put far BVH node on _todo_ stack, advance to near node
                if( aRay.m_dirIsNeg[node->axis] )
                {
                    todo[todoOffset++] = nodeNum + 1;
                    nodeNum = node->secondChildOffset;
                }
                else
                {
                    todo[todoOffset++] = node->secondChildOffset;
                    nodeNum = nodeNum + 1;
                }

                continue;
            }
        }

        if( todoOffset == 0 )
            break;

        nodeNum = todo[--todoOffset];
    }

    return hit;
}


bool BVH_PBRT::IntersectP( const RAY& aRay, float aMaxDistance ) const
{
    if( !m_nodes )
        return false;

    if( m_secondary )
        return m_secondary->IntersectP( aRay, aMaxDistance );

#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
    if( m_stackSize < 128 && aRay.m_Classification <= RAY_CLASSIFICATION::PPP )
    {
#ifdef KICAD_BVH8
        if( !m_octets.empty() )
            return traverse8<true>( aRay, nullptr, aMaxDistance );
#endif
        if( !m_quads.empty() )
            return traverse<true>( aRay, nullptr, aMaxDistance );
    }
#endif

    // Follow ray through BVH nodes to find primitive intersections
    int todoOffset = 0, nodeNum = 0;
    int todo[MAX_TODOS];
    BVH_RAY_TEST test( aRay );

    while( true )
    {
        const LinearBVHNode* node = &m_nodes[nodeNum];

        wxASSERT( todoOffset < MAX_TODOS );

        if( test.intersects( node->bounds, aMaxDistance ) )
        {
            if( node->nPrimitives > 0 )
            {
                // Intersect ray with primitives in leaf BVH node
                for( int i = 0; i < node->nPrimitives; ++i )
                {
                    const OBJECT_3D* obj = m_primitives[node->primitivesOffset + i];

                    if( obj->GetMaterial()->GetCastShadows()
                      && obj->IntersectP( aRay, aMaxDistance ) )
                        return true;
                }
            }
            else
            {
                // Put far BVH node on _todo_ stack, advance to near node
                if( aRay.m_dirIsNeg[node->axis] )
                {
                    todo[todoOffset++] = nodeNum + 1;
                    nodeNum = node->secondChildOffset;
                }
                else
                {
                    todo[todoOffset++] = node->secondChildOffset;
                    nodeNum = nodeNum + 1;
                }

                continue;
            }
        }

        if( todoOffset == 0 )
            break;

        nodeNum = todo[--todoOffset];
    }

    return false;
}
