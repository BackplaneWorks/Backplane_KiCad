// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "../shapes3D/bbox_3d.h"
#include "../ray.h"

#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
#include <emmintrin.h>
#endif

// Evaluate the same ray-slope inequalities as BBOX_3D::Intersect. The three
// lanes correspond to the destination axes x, y, z. Each compares against
// both of the other axes. Select near/far endpoints once per vector and
// reverse the test for negative directions without changing rounding order.
// Keep the scalar path for parallel rays and platforms without SSE2.
class BVH_RAY_TEST
{
public:
    explicit BVH_RAY_TEST( const RAY& aRay ) : m_ray( aRay )
    {
#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
        m_general = aRay.m_Classification <= RAY_CLASSIFICATION::PPP;
        m_origin = pack( aRay.m_Origin );
        m_inv = pack( aRay.m_InvDir );
        m_negative = _mm_cmplt_ps( pack( aRay.m_Dir ), _mm_setzero_ps() );
        m_flip = _mm_and_ps( m_negative, _mm_set1_ps( -0.0f ) );
        m_slope1 = _mm_setr_ps( aRay.ibyj, aRay.jbyk, aRay.kbyi, 0.0f );
        m_slope2 = _mm_setr_ps( aRay.ibyk, aRay.jbyi, aRay.kbyj, 0.0f );
        m_offset1 = _mm_setr_ps( aRay.c_yx, aRay.c_zy, aRay.c_xz, 0.0f );
        m_offset2 = _mm_setr_ps( aRay.c_zx, aRay.c_xy, aRay.c_yz, 0.0f );
#endif
    }

    bool intersects( const BBOX_3D& aBox, float aMax ) const
    {
#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
        if( m_general )
        {
            __m128 lo = pack( aBox.Min() );
            __m128 hi = pack( aBox.Max() );
            __m128 mask = _mm_and_ps( _mm_xor_ps( lo, hi ), m_negative );
            __m128 entry = _mm_xor_ps( lo, mask );
            __m128 exit = _mm_xor_ps( hi, mask );
            __m128 yzx = _mm_shuffle_ps( exit, exit, _MM_SHUFFLE( 3, 0, 2, 1 ) );
            __m128 zxy = _mm_shuffle_ps( exit, exit, _MM_SHUFFLE( 3, 1, 0, 2 ) );
            __m128 test1 = _mm_add_ps( _mm_sub_ps( _mm_mul_ps( m_slope1, yzx ), entry ), m_offset1 );
            __m128 test2 = _mm_add_ps( _mm_sub_ps( _mm_mul_ps( m_slope2, zxy ), entry ), m_offset2 );
            __m128 miss = _mm_cmpgt_ps( _mm_xor_ps( m_origin, m_flip ), _mm_xor_ps( exit, m_flip ) );
            miss = _mm_or_ps( miss, _mm_cmplt_ps( _mm_xor_ps( test1, m_flip ), _mm_setzero_ps() ) );
            miss = _mm_or_ps( miss, _mm_cmplt_ps( _mm_xor_ps( test2, m_flip ), _mm_setzero_ps() ) );

            __m128 t = _mm_mul_ps( _mm_sub_ps( entry, m_origin ), m_inv );
            // Match the scalar maximum, including ties and unordered values.
            __m128 txy = _mm_max_ss( _mm_shuffle_ps( t, t, _MM_SHUFFLE( 1, 1, 1, 1 ) ), t );
            __m128 txyz = _mm_max_ss( _mm_movehl_ps( t, t ), txy );
            return !_mm_movemask_ps( miss ) && _mm_cvtss_f32( txyz ) < aMax;
        }
#endif
        float t = 0;
        return aBox.Intersect( m_ray, &t ) && t < aMax;
    }

private:
    const RAY& m_ray;
#if defined( __SSE2__ ) && !defined( __FMA__ ) && !defined( KPERF_SCALAR_BVH )
    static __m128 pack( const SFVEC3F& aV ) { return _mm_setr_ps( aV.x, aV.y, aV.z, 0.0f ); }

    bool m_general;
    __m128 m_origin, m_inv, m_negative, m_flip;
    __m128 m_slope1, m_slope2, m_offset1, m_offset2;
#endif
};
