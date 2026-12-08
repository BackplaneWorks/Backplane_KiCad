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
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/gpl-3.0.html
 */

#include "multiboard_render.h"

#include <BRepLib_ToolTriangulatedShape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRep_Tool.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Face.hxx>

#include <algorithm>
#include <cmath>
#include <functional>
#include <limits>


namespace
{
using V3 = std::array<double, 3>;

constexpr double MB_DEG = M_PI / 180.0;

V3     sub( const V3& a, const V3& b ) { return { a[0] - b[0], a[1] - b[1], a[2] - b[2] }; }
double dot( const V3& a, const V3& b ) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
V3     cross( const V3& a, const V3& b )
{
    return { a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0] };
}
V3 norm( const V3& a )
{
    const double l = std::sqrt( dot( a, a ) );
    return l > 1e-300 ? V3{ a[0] / l, a[1] / l, a[2] / l } : V3{ 0, 0, 1 };
}


struct VIEW
{
    V3     eye, right, up, forward;
    double focal = 1.0;
    double cx = 0.0, cy = 0.0;

    VIEW( const MB_CAMERA& aCam, int aWidth, int aHeight )
    {
        const double y = aCam.yaw_deg * MB_DEG, p = aCam.pitch_deg * MB_DEG;
        const V3     dir{ std::cos( p ) * std::cos( y ), std::cos( p ) * std::sin( y ), std::sin( p ) };
        eye = { aCam.target[0] + dir[0] * aCam.distance, aCam.target[1] + dir[1] * aCam.distance,
                aCam.target[2] + dir[2] * aCam.distance };
        forward = norm( sub( aCam.target, eye ) );
        right = cross( forward, V3{ 0, 0, 1 } );

        if( dot( right, right ) < 1e-12 )
            right = { 1, 0, 0 };

        right = norm( right );
        up = cross( right, forward );
        focal = ( aHeight / 2.0 ) / std::tan( aCam.fov_deg * MB_DEG / 2.0 );
        cx = aWidth / 2.0;
        cy = aHeight / 2.0;
    }

    /// World -> (screen x, screen y, view depth)
    V3 toScreen( const V3& aWorld ) const
    {
        const V3     d = sub( aWorld, eye );
        const double z = dot( d, forward );
        return { cx + focal * dot( d, right ) / z, cy - focal * dot( d, up ) / z, z };
    }

    V3 toView( const V3& aWorldVector ) const
    {
        return { dot( aWorldVector, right ), dot( aWorldVector, up ), dot( aWorldVector, forward ) };
    }
};


struct RASTER
{
    int                   w, h;
    std::vector<float>    depth;   // view z (smaller is nearer)
    std::vector<float>    rgb;

    RASTER( int aW, int aH ) :
            w( aW ), h( aH ), depth( size_t( aW ) * aH, std::numeric_limits<float>::infinity() ),
            rgb( size_t( aW ) * aH * 3 )
    {
    }
};


struct SHADE_VERTEX
{
    V3 screen;   // x, y, z(view depth)
    V3 normal;   // view space
};


V3 shade( const V3& aNormal, const std::array<uint8_t, 3>& aBase )
{
    // View space: camera looks along +Z, so a surface facing the viewer has a negative Z normal.
    V3 n = norm( aNormal );

    if( n[2] > 0 )
        n = { -n[0], -n[1], -n[2] };   // two-sided lighting

    static const V3 key = norm( V3{ -0.45, 0.65, -0.62 } );
    static const V3 fill = norm( V3{ 0.6, -0.2, -0.75 } );
    static const V3 half = norm( sub( key, V3{ 0, 0, 1 } ) );

    const double diffuse = std::max( 0.0, dot( n, key ) );
    const double fillD = std::max( 0.0, dot( n, fill ) );
    const double spec = std::pow( std::max( 0.0, dot( n, half ) ), 40.0 );
    const double light = 0.30 + 0.62 * diffuse + 0.22 * fillD;

    V3 c;

    for( int k = 0; k < 3; ++k )
        c[k] = std::min( 1.0, aBase[k] / 255.0 * light + 0.28 * spec );

    return c;
}


void drawTriangle( RASTER& aRaster, const SHADE_VERTEX ( &v )[3], const std::array<uint8_t, 3>& aColor,
                   bool aOverlay )
{
    const double near = 1e-3;

    if( v[0].screen[2] < near || v[1].screen[2] < near || v[2].screen[2] < near )
        return;

    const double x0 = v[0].screen[0], y0 = v[0].screen[1];
    const double x1 = v[1].screen[0], y1 = v[1].screen[1];
    const double x2 = v[2].screen[0], y2 = v[2].screen[1];
    const double area = ( x1 - x0 ) * ( y2 - y0 ) - ( x2 - x0 ) * ( y1 - y0 );

    if( std::abs( area ) < 1e-12 )
        return;

    const int minX = std::max( 0, (int) std::floor( std::min( { x0, x1, x2 } ) ) );
    const int maxX = std::min( aRaster.w - 1, (int) std::ceil( std::max( { x0, x1, x2 } ) ) );
    const int minY = std::max( 0, (int) std::floor( std::min( { y0, y1, y2 } ) ) );
    const int maxY = std::min( aRaster.h - 1, (int) std::ceil( std::max( { y0, y1, y2 } ) ) );

    if( minX > maxX || minY > maxY )
        return;

    const double iz0 = 1.0 / v[0].screen[2], iz1 = 1.0 / v[1].screen[2], iz2 = 1.0 / v[2].screen[2];

    for( int py = minY; py <= maxY; ++py )
    {
        const double sy = py + 0.5;

        for( int px = minX; px <= maxX; ++px )
        {
            const double sx = px + 0.5;
            double       w0 = ( ( x1 - sx ) * ( y2 - sy ) - ( x2 - sx ) * ( y1 - sy ) ) / area;
            double       w1 = ( ( x2 - sx ) * ( y0 - sy ) - ( x0 - sx ) * ( y2 - sy ) ) / area;
            double       w2 = 1.0 - w0 - w1;

            if( w0 < 0 || w1 < 0 || w2 < 0 )
                continue;

            // Perspective-correct depth and attribute weights.
            const double iz = w0 * iz0 + w1 * iz1 + w2 * iz2;
            const double z = 1.0 / iz;
            const size_t idx = size_t( py ) * aRaster.w + px;

            if( !aOverlay && z >= aRaster.depth[idx] )
                continue;

            const double p0 = w0 * iz0 * z, p1 = w1 * iz1 * z, p2 = w2 * iz2 * z;
            const V3     n{ p0 * v[0].normal[0] + p1 * v[1].normal[0] + p2 * v[2].normal[0],
                            p0 * v[0].normal[1] + p1 * v[1].normal[1] + p2 * v[2].normal[1],
                            p0 * v[0].normal[2] + p1 * v[1].normal[2] + p2 * v[2].normal[2] };
            const V3 c = shade( n, aColor );

            if( aOverlay )
            {
                // Translucent, always on top: blend 70 % over whatever is there.
                for( int k = 0; k < 3; ++k )
                    aRaster.rgb[idx * 3 + k] = 0.3f * aRaster.rgb[idx * 3 + k] + 0.7f * float( c[k] );
            }
            else
            {
                aRaster.depth[idx] = float( z );

                for( int k = 0; k < 3; ++k )
                    aRaster.rgb[idx * 3 + k] = float( c[k] );
            }
        }
    }
}


void transformVertex( const gp_Trsf& aT, const MB_MESH_VERTEX& aV, V3& aPos, V3& aNormal )
{
    gp_XYZ p( aV.pos[0], aV.pos[1], aV.pos[2] );
    aT.Transforms( p );
    aPos = { p.X(), p.Y(), p.Z() };

    gp_XYZ n( aV.normal[0], aV.normal[1], aV.normal[2] );
    n.Multiply( aT.VectorialPart() );
    aNormal = { n.X(), n.Y(), n.Z() };
}
} // namespace


void MB_CAMERA::Fit( const std::array<double, 3>& aMin, const std::array<double, 3>& aMax )
{
    target = { ( aMin[0] + aMax[0] ) / 2, ( aMin[1] + aMax[1] ) / 2, ( aMin[2] + aMax[2] ) / 2 };
    const double radius = 0.5 * std::sqrt( ( aMax[0] - aMin[0] ) * ( aMax[0] - aMin[0] )
                                           + ( aMax[1] - aMin[1] ) * ( aMax[1] - aMin[1] )
                                           + ( aMax[2] - aMin[2] ) * ( aMax[2] - aMin[2] ) );
    distance = std::max( 10.0, radius / std::sin( fov_deg * MB_DEG / 2.0 ) * 0.82 );
}


bool MbItemsBounds( const std::vector<MB_RENDER_ITEM>& aItems, std::array<double, 3>& aMin,
                    std::array<double, 3>& aMax )
{
    bool any = false;
    aMin = { 1e300, 1e300, 1e300 };
    aMax = { -1e300, -1e300, -1e300 };

    for( const MB_RENDER_ITEM& item : aItems )
    {
        for( int corner = 0; corner < 8; ++corner )
        {
            gp_XYZ p( corner & 1 ? item.part->box_max[0] : item.part->box_min[0],
                      corner & 2 ? item.part->box_max[1] : item.part->box_min[1],
                      corner & 4 ? item.part->box_max[2] : item.part->box_min[2] );
            item.transform.Transforms( p );

            for( int k = 0; k < 3; ++k )
            {
                aMin[k] = std::min( aMin[k], p.Coord( k + 1 ) );
                aMax[k] = std::max( aMax[k], p.Coord( k + 1 ) );
            }

            any = true;
        }
    }

    return any;
}


std::optional<std::array<double, 2>> MB_RENDERER::Project( const std::array<double, 3>& aPoint,
                                                           const MB_CAMERA& aCamera, int aWidth,
                                                           int aHeight )
{
    VIEW     view( aCamera, aWidth, aHeight );
    const V3 s = view.toScreen( aPoint );

    if( s[2] <= 1e-3 )
        return std::nullopt;

    return std::array<double, 2>{ s[0], s[1] };
}


std::vector<uint8_t> MB_RENDERER::Render( int aWidth, int aHeight,
                                          const std::vector<MB_RENDER_ITEM>& aItems,
                                          const std::vector<MB_RENDER_OVERLAY>& aOverlays,
                                          const MB_CAMERA& aCamera, int aSupersample ) const
{
    const int ss = std::clamp( aSupersample, 1, 4 );
    const int W = std::max( 1, aWidth ) * ss;
    const int H = std::max( 1, aHeight ) * ss;

    RASTER raster( W, H );
    VIEW   view( aCamera, W, H );

    // Background: KiCad 3D viewer style vertical gradient.
    for( int y = 0; y < H; ++y )
    {
        const double t = double( y ) / std::max( 1, H - 1 );
        const float  c[3] = { float( 0.80 - 0.40 * t ), float( 0.82 - 0.40 * t ),
                              float( 0.90 - 0.38 * t ) };

        for( int x = 0; x < W; ++x )
        {
            for( int k = 0; k < 3; ++k )
                raster.rgb[( size_t( y ) * W + x ) * 3 + k] = c[k];
        }
    }

    auto drawMesh = [&]( const std::vector<MB_MESH_VERTEX>& aTris, const gp_Trsf& aT,
                         const std::function<std::array<uint8_t, 3>( size_t )>& aColor, bool aOverlay )
    {
        for( size_t t = 0; t + 2 < aTris.size(); t += 3 )
        {
            SHADE_VERTEX sv[3];

            for( int k = 0; k < 3; ++k )
            {
                V3 pos, normal;
                transformVertex( aT, aTris[t + k], pos, normal );
                sv[k].screen = view.toScreen( pos );
                sv[k].normal = view.toView( normal );
            }

            drawTriangle( raster, sv, aColor( t / 3 ), aOverlay );
        }
    };

    for( const MB_RENDER_ITEM& item : aItems )
    {
        drawMesh( item.part->triangles, item.transform,
                  [&]( size_t aTri )
                  {
                      std::array<uint8_t, 3> c = item.part->colors[aTri];

                      if( item.tint_amount > 0.0f )
                      {
                          for( int k = 0; k < 3; ++k )
                              c[k] = uint8_t( c[k] * ( 1.0f - item.tint_amount )
                                              + item.tint[k] * item.tint_amount );
                      }

                      return c;
                  },
                  false );
    }

    // Depth-discontinuity outlines give the CAD-style edge definition.
    std::vector<float> edged = raster.rgb;

    for( int y = 1; y < H - 1; ++y )
    {
        for( int x = 1; x < W - 1; ++x )
        {
            const size_t idx = size_t( y ) * W + x;
            const float  z = raster.depth[idx];
            float        maxJump = 0.0f;

            for( const auto& [dx, dy] : { std::pair{ 1, 0 }, std::pair{ -1, 0 }, std::pair{ 0, 1 },
                                          std::pair{ 0, -1 } } )
            {
                const float zn = raster.depth[size_t( y + dy ) * W + x + dx];

                if( std::isinf( z ) && std::isinf( zn ) )
                    continue;

                const float jump = std::isinf( z ) || std::isinf( zn )
                                           ? 1.0f
                                           : std::abs( zn - z ) / std::max( 1.0f, std::min( z, zn ) );
                maxJump = std::max( maxJump, jump );
            }

            if( maxJump > 0.02f && !std::isinf( z ) )
            {
                for( int k = 0; k < 3; ++k )
                    edged[idx * 3 + k] *= 0.45f;
            }
        }
    }

    raster.rgb.swap( edged );

    for( const MB_RENDER_OVERLAY& overlay : aOverlays )
    {
        drawMesh( overlay.triangles, gp_Trsf(),
                  [&]( size_t ) { return overlay.color; }, true );
    }

    // Box-filter down to the requested size.
    std::vector<uint8_t> out( size_t( aWidth ) * aHeight * 3 );

    for( int y = 0; y < aHeight; ++y )
    {
        for( int x = 0; x < aWidth; ++x )
        {
            for( int k = 0; k < 3; ++k )
            {
                float sum = 0.0f;

                for( int sy = 0; sy < ss; ++sy )
                {
                    for( int sx = 0; sx < ss; ++sx )
                        sum += raster.rgb[( size_t( y * ss + sy ) * W + x * ss + sx ) * 3 + k];
                }

                out[( size_t( y ) * aWidth + x ) * 3 + k] =
                        uint8_t( std::clamp( sum / ( ss * ss ), 0.0f, 1.0f ) * 255.0f + 0.5f );
            }
        }
    }

    return out;
}


MB_RENDER_OVERLAY MbOverlayFromShape( const TopoDS_Shape& aShape, std::array<uint8_t, 3> aColor )
{
    MB_RENDER_OVERLAY overlay;
    overlay.color = aColor;

    if( aShape.IsNull() )
        return overlay;

    BRepMesh_IncrementalMesh mesher( aShape, 0.05, Standard_False, 0.35, Standard_True );

    for( TopExp_Explorer ex( aShape, TopAbs_FACE ); ex.More(); ex.Next() )
    {
        const TopoDS_Face&           face = TopoDS::Face( ex.Current() );
        TopLoc_Location              loc;
        Handle( Poly_Triangulation ) tri = BRep_Tool::Triangulation( face, loc );

        if( tri.IsNull() )
            continue;

        if( !tri->HasNormals() )
            BRepLib_ToolTriangulatedShape::ComputeNormals( face, tri );

        const gp_Trsf trsf = loc.Transformation();

        for( int t = 1; t <= tri->NbTriangles(); ++t )
        {
            int n[3];
            tri->Triangle( t ).Get( n[0], n[1], n[2] );

            for( int k = 0; k < 3; ++k )
            {
                const gp_Pnt   p = tri->Node( n[k] ).Transformed( trsf );
                gp_Vec         d( tri->HasNormals() ? tri->Normal( n[k] ) : gp_Dir( 0, 0, 1 ) );
                d.Transform( trsf );
                MB_MESH_VERTEX v{ { float( p.X() ), float( p.Y() ), float( p.Z() ) },
                                  { float( d.X() ), float( d.Y() ), float( d.Z() ) } };
                overlay.triangles.push_back( v );
            }
        }
    }

    return overlay;
}
