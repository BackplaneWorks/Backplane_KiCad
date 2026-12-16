/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or modify it
 * under the terms of the GNU General Public License as published by the
 * Free Software Foundation; either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "openems_fdtd_solver.h"

#include "openems_csxcad_xml.h"
#include "openems_gpu_backend.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <filesystem>
#include <iomanip>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>

#ifndef _WIN32
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace OPENEMS
{

static constexpr double kPi   = 3.14159265358979323846;
static constexpr double kC0   = 299792458.0;
static constexpr double kMu0  = 4.0 * kPi * 1e-7;
static constexpr double kEps0 = 1.0 / ( kMu0 * kC0 * kC0 );
static constexpr double kEta0 = 376.730313668;

static inline size_t GridIdx( int i, int j, int k, int nx, int ny )
{
    return ( static_cast<size_t>( k ) * ny + j ) * nx + i;
}

static int FindNearestIndex( const std::vector<double>& aLines, double aCoord )
{
    auto it = std::lower_bound( aLines.begin(), aLines.end(), aCoord );
    if( it == aLines.end() )
        return static_cast<int>( aLines.size() ) - 1;
    if( it == aLines.begin() )
        return 0;

    auto prev = it - 1;
    return ( std::abs( *it - aCoord ) < std::abs( *prev - aCoord ) )
                   ? static_cast<int>( it - aLines.begin() )
                   : static_cast<int>( prev - aLines.begin() );
}

static double PointToSegmentDistSq( double px, double py, double x0, double y0, double x1, double y1 )
{
    double vx = x1 - x0;
    double vy = y1 - y0;
    double wx = px - x0;
    double wy = py - y0;
    double c1 = vx * wx + vy * wy;
    if( c1 <= 0.0 )
        return wx * wx + wy * wy;
    double c2 = vx * vx + vy * vy;
    if( c2 <= c1 )
    {
        double dx = px - x1;
        double dy = py - y1;
        return dx * dx + dy * dy;
    }
    double t  = c1 / c2;
    double dx = px - ( x0 + t * vx );
    double dy = py - ( y0 + t * vy );
    return dx * dx + dy * dy;
}

static bool PointInPolygon( double px, double py, const std::vector<std::pair<double, double>>& aVerts )
{
    bool   inside = false;
    size_t n      = aVerts.size();
    for( size_t i = 0, j = n - 1; i < n; j = i++ )
    {
        double xi        = aVerts[i].first;
        double yi        = aVerts[i].second;
        double xj        = aVerts[j].first;
        double yj        = aVerts[j].second;
        bool   intersect = ( ( yi > py ) != ( yj > py ) )
                           && ( px < ( xj - xi ) * ( py - yi ) / ( yj - yi + 1e-18 ) + xi );
        if( intersect )
            inside = !inside;
    }
    return inside;
}


/**
 * Safe argv-based subprocess launcher (no shell invocation; immune to spaces/metacharacters).
 */
static bool RunExternalProcessArgv( const std::string& aExecutable,
                                    const std::vector<std::string>& aArgs,
                                    const LOG_CALLBACK& aLog,
                                    int& aExitCodeOut )
{
    aExitCodeOut = -1;
#ifdef _WIN32
    (void) aExecutable;
    (void) aArgs;
    if( aLog )
        aLog( "External openEMS subprocess execution requires POSIX execv on this build." );
    return false;
#else
    int pipefd[2];
    if( ::pipe( pipefd ) != 0 )
        return false;

    pid_t pid = ::fork();
    if( pid < 0 )
    {
        ::close( pipefd[0] );
        ::close( pipefd[1] );
        return false;
    }

    if( pid == 0 )
    {
        ::close( pipefd[0] );
        ::dup2( pipefd[1], STDOUT_FILENO );
        ::dup2( pipefd[1], STDERR_FILENO );
        ::close( pipefd[1] );

        std::vector<char*> argv;
        argv.reserve( aArgs.size() + 2 );
        argv.push_back( const_cast<char*>( aExecutable.c_str() ) );
        for( const std::string& a : aArgs )
            argv.push_back( const_cast<char*>( a.c_str() ) );
        argv.push_back( nullptr );

        ::execv( aExecutable.c_str(), argv.data() );
        ::_exit( 127 );
    }

    ::close( pipefd[1] );
    std::string pending;
    char        buf[512];
    ssize_t     nRead = 0;

    while( ( nRead = ::read( pipefd[0], buf, sizeof( buf ) ) ) > 0 )
    {
        pending.append( buf, static_cast<size_t>( nRead ) );
        size_t pos = 0;
        while( ( pos = pending.find( '\n' ) ) != std::string::npos )
        {
            std::string line = pending.substr( 0, pos );
            pending.erase( 0, pos + 1 );
            if( !line.empty() && line.back() == '\r' )
                line.pop_back();
            if( !line.empty() && aLog )
                aLog( "[openEMS] " + line );
        }
    }

    if( !pending.empty() && aLog )
        aLog( "[openEMS] " + pending );

    ::close( pipefd[0] );

    int status = 0;
    if( ::waitpid( pid, &status, 0 ) > 0 && WIFEXITED( status ) )
        aExitCodeOut = WEXITSTATUS( status );

    return aExitCodeOut == 0;
#endif
}


struct FDTD_GRID_DATA
{
    int    nx            = 0;
    int    ny            = 0;
    int    nz            = 0;
    float  dt            = 0.0f;
    int    fieldSliceK   = 0;
    double fieldSliceZMm = 0.0;

    // 1st-order Mur ABC coefficients (c*dt - d) / (c*dt + d) on each outer face
    float murCoeffX0 = 0.0f;
    float murCoeffX1 = 0.0f;
    float murCoeffY0 = 0.0f;
    float murCoeffY1 = 0.0f;
    float murCoeffZ0 = 0.0f;
    float murCoeffZ1 = 0.0f;

    std::vector<float> dx, dy, dz;
    std::vector<float> invDx, invDy, invDz;
    std::vector<float> invDxDual, invDyDual, invDzDual;

    std::vector<float> caX, cbX, caY, cbY, caZ, cbZ;
    std::vector<float> daX, dbX, daY, dbY, daZ, dbZ;

    std::vector<GPU_PORT_DESC> ports;
    std::vector<float>         sourceWave;
};


static bool BuildFdtdGrid( const BOARD_EM_MODEL& aModel, const GLOBAL_SETTINGS& aSettings,
                           FDTD_GRID_DATA& aGrid, const LOG_CALLBACK& aLog )
{
    const auto& xMm = aModel.mesh.xLinesMm;
    const auto& yMm = aModel.mesh.yLinesMm;
    const auto& zMm = aModel.mesh.zLinesMm;

    int nx = static_cast<int>( xMm.size() );
    int ny = static_cast<int>( yMm.size() );
    int nz = static_cast<int>( zMm.size() );

    if( nx < 8 || ny < 8 || nz < 6 )
        return false;

    aGrid.nx = nx;
    aGrid.ny = ny;
    aGrid.nz = nz;

    const size_t total = static_cast<size_t>( nx ) * ny * nz;

    aGrid.dx.resize( nx );
    aGrid.dy.resize( ny );
    aGrid.dz.resize( nz );
    aGrid.invDx.resize( nx );
    aGrid.invDy.resize( ny );
    aGrid.invDz.resize( nz );
    aGrid.invDxDual.resize( nx );
    aGrid.invDyDual.resize( ny );
    aGrid.invDzDual.resize( nz );

    double minDx = 1e9, minDy = 1e9, minDz = 1e9;

    for( int i = 0; i < nx; ++i )
    {
        double d       = ( i + 1 < nx ? ( xMm[i + 1] - xMm[i] ) : ( xMm[nx - 1] - xMm[nx - 2] ) ) * 1e-3;
        d              = std::max( d, 1e-6 );
        aGrid.dx[i]    = static_cast<float>( d );
        aGrid.invDx[i] = static_cast<float>( 1.0 / d );
        minDx          = std::min( minDx, d );
    }

    for( int j = 0; j < ny; ++j )
    {
        double d       = ( j + 1 < ny ? ( yMm[j + 1] - yMm[j] ) : ( yMm[ny - 1] - yMm[ny - 2] ) ) * 1e-3;
        d              = std::max( d, 1e-6 );
        aGrid.dy[j]    = static_cast<float>( d );
        aGrid.invDy[j] = static_cast<float>( 1.0 / d );
        minDy          = std::min( minDy, d );
    }

    for( int k = 0; k < nz; ++k )
    {
        double d       = ( k + 1 < nz ? ( zMm[k + 1] - zMm[k] ) : ( zMm[nz - 1] - zMm[nz - 2] ) ) * 1e-3;
        d              = std::max( d, 1e-6 );
        aGrid.dz[k]    = static_cast<float>( d );
        aGrid.invDz[k] = static_cast<float>( 1.0 / d );
        minDz          = std::min( minDz, d );
    }

    for( int i = 0; i < nx; ++i )
    {
        double dd          = ( i > 0 && i + 1 < nx ) ? 0.5 * ( aGrid.dx[i - 1] + aGrid.dx[i] ) : aGrid.dx[i];
        aGrid.invDxDual[i] = static_cast<float>( 1.0 / dd );
    }

    for( int j = 0; j < ny; ++j )
    {
        double dd          = ( j > 0 && j + 1 < ny ) ? 0.5 * ( aGrid.dy[j - 1] + aGrid.dy[j] ) : aGrid.dy[j];
        aGrid.invDyDual[j] = static_cast<float>( 1.0 / dd );
    }

    for( int k = 0; k < nz; ++k )
    {
        double dd          = ( k > 0 && k + 1 < nz ) ? 0.5 * ( aGrid.dz[k - 1] + aGrid.dz[k] ) : aGrid.dz[k];
        aGrid.invDzDual[k] = static_cast<float>( 1.0 / dd );
    }

    // Courant-Friedrichs-Lewy stability timestep
    double cflDt = 0.95 / ( kC0 * std::sqrt( 1.0 / ( minDx * minDx ) + 1.0 / ( minDy * minDy ) + 1.0 / ( minDz * minDz ) ) );
    aGrid.dt     = static_cast<float>( cflDt );

    auto murCoeff = [&]( double aCellSizeM ) -> float
    {
        double cdt = kC0 * cflDt;
        return static_cast<float>( ( cdt - aCellSizeM ) / ( cdt + aCellSizeM ) );
    };

    aGrid.murCoeffX0 = murCoeff( aGrid.dx[0] );
    aGrid.murCoeffX1 = murCoeff( aGrid.dx[nx - 2] );
    aGrid.murCoeffY0 = murCoeff( aGrid.dy[0] );
    aGrid.murCoeffY1 = murCoeff( aGrid.dy[ny - 2] );
    aGrid.murCoeffZ0 = murCoeff( aGrid.dz[0] );
    aGrid.murCoeffZ1 = murCoeff( aGrid.dz[nz - 2] );

    // Per-edge permittivity, conductivity, and PEC masks
    std::vector<float>   epsX( total, 1.0f ), epsY( total, 1.0f ), epsZ( total, 1.0f );
    std::vector<float>   sigX( total, 0.0f ), sigY( total, 0.0f ), sigZ( total, 0.0f );
    std::vector<uint8_t> pecX( total, 0 ),    pecY( total, 0 ),    pecZ( total, 0 );

    double fCenterHz = 0.5 * ( aSettings.fStartGHz + aSettings.fStopGHz ) * 1e9;

    // 1. Rasterize dielectric stackup substrates inside board XY extent
    for( const STACKUP_LAYER& sl : aModel.stackup )
    {
        if( sl.kind != STACKUP_LAYER::KIND::DIELECTRIC )
            continue;

        float er    = static_cast<float>( std::max( 1.0, sl.epsilonR ) );
        float kappa = static_cast<float>( 2.0 * kPi * fCenterHz * kEps0 * sl.epsilonR * sl.lossTangent );

        for( int k = 0; k < nz; ++k )
        {
            double zNode = zMm[k];
            double zMid  = ( k + 1 < nz ) ? 0.5 * ( zMm[k] + zMm[k + 1] ) : zNode;
            bool   inXY  = ( zNode >= sl.zBottomMm - 1e-4 && zNode <= sl.zTopMm + 1e-4 );
            bool   inZ   = ( zMid >= sl.zBottomMm && zMid <= sl.zTopMm );

            if( !inXY && !inZ )
                continue;

            for( int j = 0; j < ny; ++j )
            {
                if( yMm[j] < aModel.yMinMm - 0.5 || yMm[j] > aModel.yMaxMm + 0.5 )
                    continue;

                for( int i = 0; i < nx; ++i )
                {
                    if( xMm[i] < aModel.xMinMm - 0.5 || xMm[i] > aModel.xMaxMm + 0.5 )
                        continue;

                    size_t id = GridIdx( i, j, k, nx, ny );
                    if( inXY )
                    {
                        bool onBoundary = ( std::abs( zNode - sl.zBottomMm ) < 0.04
                                            || std::abs( zNode - sl.zTopMm ) < 0.04 );
                        float effEr     = onBoundary ? 0.5f * ( 1.0f + er ) : er;
                        float effSig    = onBoundary ? 0.5f * kappa : kappa;
                        epsX[id] = std::max( epsX[id], effEr );
                        epsY[id] = std::max( epsY[id], effEr );
                        sigX[id] = std::max( sigX[id], effSig );
                        sigY[id] = std::max( sigY[id], effSig );
                    }
                    if( inZ )
                    {
                        epsZ[id] = er;
                        sigZ[id] = kappa;
                    }
                }
            }
        }
    }

    auto stampMetalXY = [&]( int i, int j, int k )
    {
        if( i < 1 || i >= nx - 1 || j < 1 || j >= ny - 1 || k < 1 || k >= nz - 1 )
            return;

        size_t id = GridIdx( i, j, k, nx, ny );
        pecX[id]  = 1;
        pecY[id]  = 1;
    };

    std::set<PCB_LAYER_ID> layersWithCopper;

    // 2. Rasterize copper segments
    for( const COPPER_SEGMENT& seg : aModel.segments )
    {
        layersWithCopper.insert( seg.layer );
        int    k     = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( seg.layer ) );
        double hw    = seg.widthMm * 0.5;
        double hwSq  = hw * hw;
        double minSX = std::min( seg.x0Mm, seg.x1Mm ) - hw;
        double maxSX = std::max( seg.x0Mm, seg.x1Mm ) + hw;
        double minSY = std::min( seg.y0Mm, seg.y1Mm ) - hw;
        double maxSY = std::max( seg.y0Mm, seg.y1Mm ) + hw;

        for( int j = 1; j < ny - 1; ++j )
        {
            if( yMm[j] < minSY - 0.5 || yMm[j] > maxSY + 0.5 )
                continue;

            for( int i = 1; i < nx - 1; ++i )
            {
                if( xMm[i] < minSX - 0.5 || xMm[i] > maxSX + 0.5 )
                    continue;

                double exX = ( i + 1 < nx ) ? 0.5 * ( xMm[i] + xMm[i + 1] ) : xMm[i];
                double eyY = ( j + 1 < ny ) ? 0.5 * ( yMm[j] + yMm[j + 1] ) : yMm[j];

                if( PointToSegmentDistSq( exX, yMm[j], seg.x0Mm, seg.y0Mm, seg.x1Mm, seg.y1Mm ) <= hwSq )
                    pecX[GridIdx( i, j, k, nx, ny )] = 1;

                if( PointToSegmentDistSq( xMm[i], eyY, seg.x0Mm, seg.y0Mm, seg.x1Mm, seg.y1Mm ) <= hwSq )
                    pecY[GridIdx( i, j, k, nx, ny )] = 1;
            }
        }
    }

    // 3. Rasterize copper pads
    for( const COPPER_PAD& pad : aModel.pads )
    {
        layersWithCopper.insert( pad.layer );
        int    k    = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( pad.layer ) );
        double hx   = pad.sizeXMm * 0.5;
        double hy   = pad.sizeYMm * 0.5;
        double rad  = std::max( hx, hy );
        double rad2 = rad * rad;

        for( int j = 1; j < ny - 1; ++j )
        {
            if( std::abs( yMm[j] - pad.yMm ) > rad + 0.5 )
                continue;

            for( int i = 1; i < nx - 1; ++i )
            {
                if( std::abs( xMm[i] - pad.xMm ) > rad + 0.5 )
                    continue;

                double dxp = xMm[i] - pad.xMm;
                double dyp = yMm[j] - pad.yMm;
                bool   hit = pad.isRound ? ( dxp * dxp + dyp * dyp <= rad2 )
                                         : ( std::abs( dxp ) <= hx && std::abs( dyp ) <= hy );

                if( hit )
                    stampMetalXY( i, j, k );
            }
        }

        if( pad.isThrough )
        {
            int kBot = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( B_Cu ) );
            int kTop = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( F_Cu ) );
            int ic   = FindNearestIndex( xMm, pad.xMm );
            int jc   = FindNearestIndex( yMm, pad.yMm );

            for( int kz = std::min( kBot, kTop ); kz < std::max( kBot, kTop ); ++kz )
                pecZ[GridIdx( ic, jc, kz, nx, ny )] = 1;
        }
    }

    // 4. Rasterize copper zone polygons
    for( const COPPER_POLY& poly : aModel.polygons )
    {
        if( poly.verticesMm.size() < 3 )
            continue;

        layersWithCopper.insert( poly.layer );
        int k = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( poly.layer ) );

        double pMinX = 1e9, pMaxX = -1e9, pMinY = 1e9, pMaxY = -1e9;
        for( const auto& [vx, vy] : poly.verticesMm )
        {
            pMinX = std::min( pMinX, vx );
            pMaxX = std::max( pMaxX, vx );
            pMinY = std::min( pMinY, vy );
            pMaxY = std::max( pMaxY, vy );
        }

        for( int j = 1; j < ny - 1; ++j )
        {
            if( yMm[j] < pMinY - 0.1 || yMm[j] > pMaxY + 0.1 )
                continue;

            for( int i = 1; i < nx - 1; ++i )
            {
                if( xMm[i] < pMinX - 0.1 || xMm[i] > pMaxX + 0.1 )
                    continue;

                if( PointInPolygon( xMm[i], yMm[j], poly.verticesMm ) )
                    stampMetalXY( i, j, k );
            }
        }
    }

    // 5. Rasterize vias
    for( const COPPER_VIA& via : aModel.vias )
    {
        int k0 = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( via.bottomLayer ) );
        int k1 = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( via.topLayer ) );
        if( k0 > k1 )
            std::swap( k0, k1 );

        double r  = 0.5 * via.diameterMm;
        double r2 = r * r;

        for( int j = 1; j < ny - 1; ++j )
        {
            if( std::abs( yMm[j] - via.yMm ) > r + 0.5 )
                continue;

            for( int i = 1; i < nx - 1; ++i )
            {
                if( std::abs( xMm[i] - via.xMm ) > r + 0.5 )
                    continue;

                double dxv = xMm[i] - via.xMm;
                double dyv = yMm[j] - via.yMm;
                if( dxv * dxv + dyv * dyv <= r2 )
                {
                    stampMetalXY( i, j, k0 );
                    stampMetalXY( i, j, k1 );
                    for( int kz = k0; kz < k1; ++kz )
                        pecZ[GridIdx( i, j, kz, nx, ny )] = 1;
                }
            }
        }
    }

    // 6. Synthesize microstrip ground reference plane if port reference layer has zero copper polygons
    for( const PORT_CONFIG& port : aModel.ports )
    {
        if( layersWithCopper.count( port.referenceLayer ) == 0 )
        {
            layersWithCopper.insert( port.referenceLayer );
            int kRef = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( port.referenceLayer ) );
            for( int j = 1; j < ny - 1; ++j )
            {
                if( yMm[j] < aModel.yMinMm - 0.5 || yMm[j] > aModel.yMaxMm + 0.5 )
                    continue;
                for( int i = 1; i < nx - 1; ++i )
                {
                    if( xMm[i] < aModel.xMinMm - 0.5 || xMm[i] > aModel.xMaxMm + 0.5 )
                        continue;
                    stampMetalXY( i, j, kRef );
                }
            }

            if( aLog )
                aLog( "Note: Reference layer has no copper zones; applying microstrip ground reference plane." );
        }
    }

    // 7. Configure lumped resistive ports
    aGrid.ports.clear();
    int primarySignalK = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( F_Cu ) );

    for( const PORT_CONFIG& p : aModel.ports )
    {
        int i0   = FindNearestIndex( xMm, p.xMm - 0.5 * p.widthMm );
        int i1   = FindNearestIndex( xMm, p.xMm + 0.5 * p.widthMm );
        int j0   = FindNearestIndex( yMm, p.yMm - 0.5 * p.lengthMm );
        int j1   = FindNearestIndex( yMm, p.yMm + 0.5 * p.lengthMm );
        int kSig = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( p.signalLayer ) );
        int kRef = FindNearestIndex( zMm, aModel.GetCopperLayerZMidMm( p.referenceLayer ) );

        int k0 = std::min( kSig, kRef );
        int k1 = std::max( kSig, kRef );

        i0 = std::clamp( i0, 2, nx - 3 );
        i1 = std::clamp( std::max( i0, i1 ), 2, nx - 3 );
        j0 = std::clamp( j0, 2, ny - 3 );
        j1 = std::clamp( std::max( j0, j1 ), 2, ny - 3 );
        k0 = std::clamp( k0, 1, nz - 3 );
        k1 = std::clamp( std::max( k0 + 1, k1 ), 2, nz - 2 );

        double widthM = 0.0;
        for( int i = i0; i <= i1; ++i )
            widthM += 1.0 / aGrid.invDxDual[i];

        double lenM = 0.0;
        for( int j = j0; j <= j1; ++j )
            lenM += 1.0 / aGrid.invDyDual[j];

        double heightM = 0.0;
        for( int k = k0; k < k1; ++k )
            heightM += aGrid.dz[k];

        double areaM2    = std::max( 1e-12, widthM * lenM );
        double rOhm      = std::max( 1.0, p.impedanceOhm );
        float  sigmaPort = static_cast<float>( heightM / ( rOhm * areaM2 ) );

        for( int k = k0; k < k1; ++k )
        {
            for( int j = j0; j <= j1; ++j )
            {
                for( int i = i0; i <= i1; ++i )
                {
                    size_t id = GridIdx( i, j, k, nx, ny );
                    pecZ[id]  = 0;
                    sigZ[id] += sigmaPort;
                }
            }
        }

        for( int j = j0; j <= j1; ++j )
        {
            for( int i = i0; i <= i1; ++i )
            {
                stampMetalXY( i, j, k0 );
                stampMetalXY( i, j, k1 );
            }
        }

        GPU_PORT_DESC pd{};
        pd.i0             = i0;
        pd.i1             = i1;
        pd.j0             = j0;
        pd.j1             = j1;
        pd.k0             = k0;
        pd.k1             = k1;
        pd.kMid           = ( k0 + k1 ) / 2;
        pd.active         = p.active ? 1 : 0;
        pd.impedanceOhm   = static_cast<float>( rOhm );
        pd.areaM2         = static_cast<float>( areaM2 );
        pd.heightM        = static_cast<float>( heightM );
        pd.invCellCountXY = 1.0f / static_cast<float>( ( i1 - i0 + 1 ) * ( j1 - j0 + 1 ) );
        aGrid.ports.push_back( pd );

        if( p.active )
            primarySignalK = std::max( k0, kSig - 1 );
    }

    aGrid.fieldSliceK   = std::clamp( primarySignalK, 1, nz - 2 );
    aGrid.fieldSliceZMm = zMm[aGrid.fieldSliceK];

    // 8. Precompute branchless FDTD coefficients:
    // - PML_8: 8-cell graded matched-impedance PML (sigma_e/eps0 == sigma_m/mu0) + Mur 1st-order outer termination
    // - MUR:   pure 1st-order Mur ABC on all 6 outer faces (zero interior sponge)
    // - PEC:   perfect electric conductor outer walls (tangential E = 0)
    // - PMC:   perfect magnetic conductor outer walls (tangential H = 0)
    BOUNDARY_TYPE bc       = aSettings.GetBoundary();
    int           pmlThick = ( bc == BOUNDARY_TYPE::PML_8 ) ? 8 : 0;
    double        avgCellM = ( minDx + minDy + minDz ) / 3.0;
    double        sigMaxE  = ( pmlThick > 0 ) ? ( 2.6 / ( kEta0 * std::max( avgCellM, 1e-4 ) * pmlThick ) ) : 0.0;

    auto pmlFactor = [&]( int idx, int n ) -> double
    {
        if( pmlThick <= 0 )
            return 0.0;
        int dist = std::min( idx, n - 1 - idx );
        if( dist >= pmlThick )
            return 0.0;
        double u = static_cast<double>( pmlThick - dist ) / static_cast<double>( pmlThick );
        return u * u * u;
    };

    aGrid.caX.resize( total ); aGrid.cbX.resize( total );
    aGrid.caY.resize( total ); aGrid.cbY.resize( total );
    aGrid.caZ.resize( total ); aGrid.cbZ.resize( total );
    aGrid.daX.resize( total ); aGrid.dbX.resize( total );
    aGrid.daY.resize( total ); aGrid.dbY.resize( total );
    aGrid.daZ.resize( total ); aGrid.dbZ.resize( total );

    double dt = static_cast<double>( aGrid.dt );

    for( int k = 0; k < nz; ++k )
    {
        double fz = pmlFactor( k, nz );
        for( int j = 0; j < ny; ++j )
        {
            double fy = pmlFactor( j, ny );
            for( int i = 0; i < nx; ++i )
            {
                double fx        = pmlFactor( i, nx );
                double fpml      = std::min( 1.5, fx + fy + fz );
                size_t id        = GridIdx( i, j, k, nx, ny );
                bool   outerFace = ( i == 0 || i == nx - 1 || j == 0 || j == ny - 1 || k == 0 || k == nz - 1 );

                double pmlSigE = sigMaxE * fpml;
                double pmlSigM = pmlSigE * ( kMu0 / kEps0 );

                auto fillE = [&]( float epsRel, float sigVal, uint8_t isPec, float& ca, float& cb )
                {
                    if( isPec || ( outerFace && bc == BOUNDARY_TYPE::PEC ) )
                    {
                        ca = 0.0f;
                        cb = 0.0f;
                        return;
                    }
                    double eps   = kEps0 * static_cast<double>( epsRel );
                    double sig   = static_cast<double>( sigVal ) + pmlSigE * static_cast<double>( epsRel );
                    double alpha = ( sig * dt ) / ( 2.0 * eps );
                    double denom = 1.0 + alpha;
                    ca           = static_cast<float>( ( 1.0 - alpha ) / denom );
                    cb           = static_cast<float>( ( dt / eps ) / denom );
                };

                auto fillH = [&]( float& da, float& db )
                {
                    if( outerFace && bc == BOUNDARY_TYPE::PMC )
                    {
                        da = 0.0f;
                        db = 0.0f;
                        return;
                    }
                    double alpha = ( pmlSigM * dt ) / ( 2.0 * kMu0 );
                    double denom = 1.0 + alpha;
                    da           = static_cast<float>( ( 1.0 - alpha ) / denom );
                    db           = static_cast<float>( ( dt / kMu0 ) / denom );
                };

                fillE( epsX[id], sigX[id], pecX[id], aGrid.caX[id], aGrid.cbX[id] );
                fillE( epsY[id], sigY[id], pecY[id], aGrid.caY[id], aGrid.cbY[id] );
                fillE( epsZ[id], sigZ[id], pecZ[id], aGrid.caZ[id], aGrid.cbZ[id] );

                fillH( aGrid.daX[id], aGrid.dbX[id] );
                fillH( aGrid.daY[id], aGrid.dbY[id] );
                fillH( aGrid.daZ[id], aGrid.dbZ[id] );
            }
        }
    }

    // 9. Precompute source excitation waveform V_src(t)
    int maxSteps = aSettings.maxTimesteps;
    aGrid.sourceWave.resize( maxSteps, 0.0f );

    double fStartHz = aSettings.fStartGHz * 1e9;
    double fStopHz  = aSettings.fStopGHz * 1e9;
    double f0       = 0.5 * ( fStartHz + fStopHz );
    double fc       = std::max( 0.1e9, 0.5 * ( fStopHz - fStartHz ) );

    EXCITATION_TYPE exc = aSettings.GetExcitation();

    if( exc == EXCITATION_TYPE::GAUSSIAN_PULSE )
    {
        bool   baseband = ( fStartHz <= 0.15 * fStopHz );
        double tau      = baseband ? ( 0.42 / fStopHz ) : ( 0.85 / ( kPi * fc ) );
        double t0       = 3.5 * tau;

        for( int n = 0; n < maxSteps; ++n )
        {
            double t            = n * dt;
            double arg          = ( t - t0 ) / tau;
            double env          = std::exp( -arg * arg );
            double val          = baseband ? env : ( env * std::cos( 2.0 * kPi * f0 * ( t - t0 ) ) );
            aGrid.sourceWave[n] = static_cast<float>( val );
        }
    }
    else if( exc == EXCITATION_TYPE::SINUSOIDAL )
    {
        double ramp = 2.0 / std::max( 1e8, f0 );
        for( int n = 0; n < maxSteps; ++n )
        {
            double t            = n * dt;
            double w            = std::min( 1.0, t / ramp );
            aGrid.sourceWave[n] = static_cast<float>( w * std::sin( 2.0 * kPi * f0 * t ) );
        }
    }
    else // DIRAC
    {
        double tau = 0.25 / std::max( 1e9, fStopHz );
        double t0  = 4.0 * tau;
        for( int n = 0; n < maxSteps; ++n )
        {
            double arg          = ( n * dt - t0 ) / tau;
            aGrid.sourceWave[n] = static_cast<float>( std::exp( -arg * arg ) );
        }
    }

    return true;
}


class SIMPLE_BARRIER
{
public:
    explicit SIMPLE_BARRIER( int aThreads ) :
            m_threshold( aThreads ), m_count( aThreads ), m_generation( 0 )
    {}

    void Wait()
    {
        std::unique_lock<std::mutex> lk( m_mtx );
        int                          gen = m_generation;
        if( --m_count == 0 )
        {
            ++m_generation;
            m_count = m_threshold;
            m_cv.notify_all();
        }
        else
        {
            m_cv.wait( lk, [&]() { return gen != m_generation; } );
        }
    }

private:
    std::mutex              m_mtx;
    std::condition_variable m_cv;
    int                     m_threshold;
    int                     m_count;
    int                     m_generation;
};


static bool RunCpuFdtd( const FDTD_GRID_DATA& aGrid, const GLOBAL_SETTINGS& aSettings,
                        int aNumThreads, bool aRecordFieldMap, GPU_FDTD_OUTPUT& aOut,
                        std::atomic<bool>* aCancelFlag, const PROGRESS_CALLBACK& aProgressCb,
                        std::string& aErrorOut )
{
    const int    nx         = aGrid.nx;
    const int    ny         = aGrid.ny;
    const int    nz         = aGrid.nz;
    const size_t totalCells = static_cast<size_t>( nx ) * ny * nz;
    const int    nPorts     = static_cast<int>( aGrid.ports.size() );
    const int    maxSteps   = aSettings.maxTimesteps;
    const bool   useMur     = ( aSettings.GetBoundary() == BOUNDARY_TYPE::MUR
                                || aSettings.GetBoundary() == BOUNDARY_TYPE::PML_8 );

    std::vector<float> Ex( totalCells, 0.0f ), Ey( totalCells, 0.0f ), Ez( totalCells, 0.0f );
    std::vector<float> Hx( totalCells, 0.0f ), Hy( totalCells, 0.0f ), Hz( totalCells, 0.0f );

    // 1st-order Mur ABC saved neighbor planes (exact match to OpenCL fdtd_mur_save / fdtd_mur_apply)
    std::vector<float> murX0Ey, murX0Ez, murX1Ey, murX1Ez;
    std::vector<float> murY0Ex, murY0Ez, murY1Ex, murY1Ez;
    std::vector<float> murZ0Ex, murZ0Ey, murZ1Ex, murZ1Ey;
    if( useMur )
    {
        murX0Ey.assign( static_cast<size_t>( ny ) * nz, 0.0f );
        murX0Ez.assign( static_cast<size_t>( ny ) * nz, 0.0f );
        murX1Ey.assign( static_cast<size_t>( ny ) * nz, 0.0f );
        murX1Ez.assign( static_cast<size_t>( ny ) * nz, 0.0f );
        murY0Ex.assign( static_cast<size_t>( nx ) * nz, 0.0f );
        murY0Ez.assign( static_cast<size_t>( nx ) * nz, 0.0f );
        murY1Ex.assign( static_cast<size_t>( nx ) * nz, 0.0f );
        murY1Ez.assign( static_cast<size_t>( nx ) * nz, 0.0f );
        murZ0Ex.assign( static_cast<size_t>( nx ) * ny, 0.0f );
        murZ0Ey.assign( static_cast<size_t>( nx ) * ny, 0.0f );
        murZ1Ex.assign( static_cast<size_t>( nx ) * ny, 0.0f );
        murZ1Ey.assign( static_cast<size_t>( nx ) * ny, 0.0f );
    }

    aOut.portVoltage.assign( static_cast<size_t>( maxSteps ) * std::max( 1, nPorts ), 0.0f );
    aOut.portCurrent.assign( static_cast<size_t>( maxSteps ) * std::max( 1, nPorts ), 0.0f );
    if( aRecordFieldMap )
        aOut.fieldSliceXY.assign( static_cast<size_t>( nx ) * ny, 0.0f );
    aOut.energySteps.clear();
    aOut.energyDb.clear();

    const int nThreads = std::clamp( aNumThreads, 1, std::max( 1, nz - 1 ) );

    auto murSave = [&]()
    {
        for( int v = 0; v < nz; ++v )
        {
            for( int u = 0; u < ny; ++u )
            {
                size_t off   = static_cast<size_t>( v ) * ny + u;
                murX0Ey[off] = Ey[GridIdx( 1, u, v, nx, ny )];
                murX0Ez[off] = Ez[GridIdx( 1, u, v, nx, ny )];
                murX1Ey[off] = Ey[GridIdx( nx - 2, u, v, nx, ny )];
                murX1Ez[off] = Ez[GridIdx( nx - 2, u, v, nx, ny )];
            }
            for( int u = 0; u < nx; ++u )
            {
                size_t off   = static_cast<size_t>( v ) * nx + u;
                murY0Ex[off] = Ex[GridIdx( u, 1, v, nx, ny )];
                murY0Ez[off] = Ez[GridIdx( u, 1, v, nx, ny )];
                murY1Ex[off] = Ex[GridIdx( u, ny - 2, v, nx, ny )];
                murY1Ez[off] = Ez[GridIdx( u, ny - 2, v, nx, ny )];
            }
        }
        for( int v = 0; v < ny; ++v )
        {
            for( int u = 0; u < nx; ++u )
            {
                size_t off   = static_cast<size_t>( v ) * nx + u;
                murZ0Ex[off] = Ex[GridIdx( u, v, 1, nx, ny )];
                murZ0Ey[off] = Ey[GridIdx( u, v, 1, nx, ny )];
                murZ1Ex[off] = Ex[GridIdx( u, v, nz - 2, nx, ny )];
                murZ1Ey[off] = Ey[GridIdx( u, v, nz - 2, nx, ny )];
            }
        }
    };

    auto murApply = [&]()
    {
        for( int v = 1; v < nz - 1; ++v )
        {
            for( int u = 1; u < ny - 1; ++u )
            {
                size_t off = static_cast<size_t>( v ) * ny + u;
                size_t b0  = GridIdx( 0, u, v, nx, ny );
                size_t i0  = GridIdx( 1, u, v, nx, ny );
                Ey[b0]     = murX0Ey[off] + aGrid.murCoeffX0 * ( Ey[i0] - Ey[b0] );
                Ez[b0]     = murX0Ez[off] + aGrid.murCoeffX0 * ( Ez[i0] - Ez[b0] );

                size_t b1 = GridIdx( nx - 1, u, v, nx, ny );
                size_t i1 = GridIdx( nx - 2, u, v, nx, ny );
                Ey[b1]    = murX1Ey[off] + aGrid.murCoeffX1 * ( Ey[i1] - Ey[b1] );
                Ez[b1]    = murX1Ez[off] + aGrid.murCoeffX1 * ( Ez[i1] - Ez[b1] );
            }
            for( int u = 1; u < nx - 1; ++u )
            {
                size_t off = static_cast<size_t>( v ) * nx + u;
                size_t b0  = GridIdx( u, 0, v, nx, ny );
                size_t i0  = GridIdx( u, 1, v, nx, ny );
                Ex[b0]     = murY0Ex[off] + aGrid.murCoeffY0 * ( Ex[i0] - Ex[b0] );
                Ez[b0]     = murY0Ez[off] + aGrid.murCoeffY0 * ( Ez[i0] - Ez[b0] );

                size_t b1 = GridIdx( u, ny - 1, v, nx, ny );
                size_t i1 = GridIdx( u, ny - 2, v, nx, ny );
                Ex[b1]    = murY1Ex[off] + aGrid.murCoeffY1 * ( Ex[i1] - Ex[b1] );
                Ez[b1]    = murY1Ez[off] + aGrid.murCoeffY1 * ( Ez[i1] - Ez[b1] );
            }
        }
        for( int v = 1; v < ny - 1; ++v )
        {
            for( int u = 1; u < nx - 1; ++u )
            {
                size_t off = static_cast<size_t>( v ) * nx + u;
                size_t b0  = GridIdx( u, v, 0, nx, ny );
                size_t i0  = GridIdx( u, v, 1, nx, ny );
                Ex[b0]     = murZ0Ex[off] + aGrid.murCoeffZ0 * ( Ex[i0] - Ex[b0] );
                Ey[b0]     = murZ0Ey[off] + aGrid.murCoeffZ0 * ( Ey[i0] - Ey[b0] );

                size_t b1 = GridIdx( u, v, nz - 1, nx, ny );
                size_t i1 = GridIdx( u, v, nz - 2, nx, ny );
                Ex[b1]    = murZ1Ex[off] + aGrid.murCoeffZ1 * ( Ex[i1] - Ex[b1] );
                Ey[b1]    = murZ1Ey[off] + aGrid.murCoeffZ1 * ( Ey[i1] - Ey[b1] );
            }
        }
    };

    auto updateHRange = [&]( int kBegin, int kEnd )
    {
        for( int k = kBegin; k < kEnd; ++k )
        {
            float iz = aGrid.invDz[k];
            for( int j = 0; j < ny - 1; ++j )
            {
                float  iy   = aGrid.invDy[j];
                size_t base = GridIdx( 0, j, k, nx, ny );
                for( int i = 0; i < nx - 1; ++i )
                {
                    size_t id   = base + i;
                    size_t idXp = id + 1;
                    size_t idYp = id + nx;
                    size_t idZp = id + static_cast<size_t>( nx ) * ny;

                    float ez0 = Ez[id];
                    float ey0 = Ey[id];
                    float ex0 = Ex[id];

                    float curlEx = ( Ez[idYp] - ez0 ) * iy - ( Ey[idZp] - ey0 ) * iz;
                    float curlEy = ( Ex[idZp] - ex0 ) * iz - ( Ez[idXp] - ez0 ) * aGrid.invDx[i];
                    float curlEz = ( Ey[idXp] - ey0 ) * aGrid.invDx[i] - ( Ex[idYp] - ex0 ) * iy;

                    Hx[id] = aGrid.daX[id] * Hx[id] - aGrid.dbX[id] * curlEx;
                    Hy[id] = aGrid.daY[id] * Hy[id] - aGrid.dbY[id] * curlEy;
                    Hz[id] = aGrid.daZ[id] * Hz[id] - aGrid.dbZ[id] * curlEz;
                }
            }
        }
    };

    auto updateERange = [&]( int kBegin, int kEnd )
    {
        for( int k = kBegin; k < kEnd; ++k )
        {
            float iz = aGrid.invDzDual[k];
            for( int j = 0; j < ny - 1; ++j )
            {
                float  iy   = aGrid.invDyDual[j];
                size_t base = GridIdx( 0, j, k, nx, ny );
                for( int i = 0; i < nx - 1; ++i )
                {
                    size_t id   = base + i;
                    size_t idXm = id - 1;
                    size_t idYm = id - nx;
                    size_t idZm = id - static_cast<size_t>( nx ) * ny;

                    float hx0 = Hx[id];
                    float hy0 = Hy[id];
                    float hz0 = Hz[id];

                    if( j > 0 && k > 0 )
                    {
                        float curlHx = ( hz0 - Hz[idYm] ) * iy - ( hy0 - Hy[idZm] ) * iz;
                        Ex[id]       = aGrid.caX[id] * Ex[id] + aGrid.cbX[id] * curlHx;
                    }

                    if( i > 0 && k > 0 )
                    {
                        float curlHy = ( hx0 - Hx[idZm] ) * iz - ( hz0 - Hz[idXm] ) * aGrid.invDxDual[i];
                        Ey[id]       = aGrid.caY[id] * Ey[id] + aGrid.cbY[id] * curlHy;
                    }

                    if( i > 0 && j > 0 )
                    {
                        float curlHz = ( hy0 - Hy[idXm] ) * aGrid.invDxDual[i] - ( hx0 - Hx[idYm] ) * iy;
                        Ez[id]       = aGrid.caZ[id] * Ez[id] + aGrid.cbZ[id] * curlHz;
                    }
                }
            }
        }
    };

    auto applyPortsAndProbes = [&]( int step )
    {
        float vSrc = ( step < static_cast<int>( aGrid.sourceWave.size() ) ) ? aGrid.sourceWave[step] : 0.0f;

        for( int p = 0; p < nPorts; ++p )
        {
            const GPU_PORT_DESC& pd = aGrid.ports[p];

            if( pd.active != 0 && vSrc != 0.0f )
            {
                float jImp = vSrc / ( pd.impedanceOhm * pd.areaM2 );
                for( int k = pd.k0; k < pd.k1; ++k )
                {
                    for( int j = pd.j0; j <= pd.j1; ++j )
                    {
                        for( int i = pd.i0; i <= pd.i1; ++i )
                        {
                            size_t id = GridIdx( i, j, k, nx, ny );
                            Ez[id] -= aGrid.cbZ[id] * jImp;
                        }
                    }
                }
            }

            float vSum = 0.0f;
            for( int j = pd.j0; j <= pd.j1; ++j )
            {
                for( int i = pd.i0; i <= pd.i1; ++i )
                {
                    float vCol = 0.0f;
                    for( int k = pd.k0; k < pd.k1; ++k )
                        vCol -= Ez[GridIdx( i, j, k, nx, ny )] * aGrid.dz[k];
                    vSum += vCol;
                }
            }

            float iLoop = 0.0f;
            int   km    = pd.kMid;
            int   jm    = std::max( pd.j0 - 1, 0 );
            int   jp    = std::min( pd.j1, ny - 2 );
            int   im    = std::max( pd.i0 - 1, 0 );
            int   ip    = std::min( pd.i1, nx - 2 );

            for( int i = pd.i0; i <= pd.i1; ++i )
            {
                float w = 1.0f / aGrid.invDxDual[i];
                iLoop += Hx[GridIdx( i, jm, km, nx, ny )] * w;
                iLoop -= Hx[GridIdx( i, jp, km, nx, ny )] * w;
            }

            for( int j = pd.j0; j <= pd.j1; ++j )
            {
                float w = 1.0f / aGrid.invDyDual[j];
                iLoop += Hy[GridIdx( ip, j, km, nx, ny )] * w;
                iLoop -= Hy[GridIdx( im, j, km, nx, ny )] * w;
            }

            aOut.portVoltage[static_cast<size_t>( step ) * nPorts + p] = vSum * pd.invCellCountXY;
            aOut.portCurrent[static_cast<size_t>( step ) * nPorts + p] = iLoop;
        }

        if( aRecordFieldMap && ( step % 8 == 0 ) )
        {
            int ks = aGrid.fieldSliceK;
            for( int j = 0; j < ny; ++j )
            {
                for( int i = 0; i < nx; ++i )
                {
                    size_t id  = GridIdx( i, j, ks, nx, ny );
                    float  mag = std::sqrt( Ex[id] * Ex[id] + Ey[id] * Ey[id] + Ez[id] * Ez[id] );
                    size_t out = static_cast<size_t>( j ) * nx + i;
                    if( mag > aOut.fieldSliceXY[out] )
                        aOut.fieldSliceXY[out] = mag;
                }
            }
        }
    };

    auto computeEnergy = [&]() -> double
    {
        double e = 0.0;
        for( size_t idx = 0; idx < totalCells; ++idx )
            e += static_cast<double>( Ex[idx] ) * Ex[idx] + static_cast<double>( Ey[idx] ) * Ey[idx]
                 + static_cast<double>( Ez[idx] ) * Ez[idx];
        return e;
    };

    auto      tStart     = std::chrono::steady_clock::now();
    int       executed   = 0;
    double    peakEnergy = 0.0;
    const int chunkSteps = 200;

    if( nThreads <= 1 )
    {
        for( int step = 0; step < maxSteps; ++step )
        {
            if( aCancelFlag && aCancelFlag->load( std::memory_order_relaxed ) )
            {
                aErrorOut = "Simulation cancelled by user.";
                return false;
            }

            updateHRange( 0, nz - 1 );
            if( useMur )
                murSave();
            updateERange( 0, nz - 1 );
            if( useMur )
                murApply();
            applyPortsAndProbes( step );
            executed = step + 1;

            if( executed % chunkSteps == 0 || executed == maxSteps )
            {
                double energy = computeEnergy();
                if( energy > peakEnergy )
                    peakEnergy = energy;

                double energyDb = ( peakEnergy > 1e-30 && energy > 1e-30 )
                                          ? 10.0 * std::log10( energy / peakEnergy )
                                          : 0.0;

                aOut.energySteps.push_back( executed );
                aOut.energyDb.push_back( static_cast<float>( energyDb ) );

                double elapsedSec = std::chrono::duration<double>( std::chrono::steady_clock::now() - tStart ).count();
                double mSamples   = ( elapsedSec > 1e-9 )
                                            ? ( static_cast<double>( totalCells ) * executed ) / ( elapsedSec * 1e6 )
                                            : 0.0;

                if( aProgressCb )
                    aProgressCb( executed, maxSteps, energyDb, mSamples );

                if( executed >= std::min( 600, maxSteps / 2 ) && peakEnergy > 1e-20
                    && energyDb <= aSettings.endCriteriaDb )
                {
                    break;
                }
            }
        }
    }
    else
    {
        SIMPLE_BARRIER    barrier( nThreads );
        std::atomic<bool> stopLoop{ false };
        std::atomic<bool> cancelled{ false };

        std::vector<std::thread> workers;
        workers.reserve( nThreads );

        for( int tid = 0; tid < nThreads; ++tid )
        {
            int kBegin = ( tid * ( nz - 1 ) ) / nThreads;
            int kEnd   = ( ( tid + 1 ) * ( nz - 1 ) ) / nThreads;

            workers.emplace_back(
                    [&, tid, kBegin, kEnd]()
                    {
                        for( int step = 0; step < maxSteps; ++step )
                        {
                            if( stopLoop.load( std::memory_order_relaxed ) )
                                break;

                            updateHRange( kBegin, kEnd );
                            barrier.Wait();

                            if( useMur && tid == 0 )
                                murSave();
                            if( useMur )
                                barrier.Wait();

                            updateERange( kBegin, kEnd );
                            barrier.Wait();

                            if( tid == 0 )
                            {
                                if( useMur )
                                    murApply();
                                applyPortsAndProbes( step );
                                executed = step + 1;

                                if( aCancelFlag && aCancelFlag->load( std::memory_order_relaxed ) )
                                {
                                    cancelled.store( true, std::memory_order_relaxed );
                                    stopLoop.store( true, std::memory_order_relaxed );
                                }
                                else if( executed % chunkSteps == 0 || executed == maxSteps )
                                {
                                    double energy = computeEnergy();
                                    if( energy > peakEnergy )
                                        peakEnergy = energy;

                                    double energyDb = ( peakEnergy > 1e-30 && energy > 1e-30 )
                                                              ? 10.0 * std::log10( energy / peakEnergy )
                                                              : 0.0;

                                    aOut.energySteps.push_back( executed );
                                    aOut.energyDb.push_back( static_cast<float>( energyDb ) );

                                    double elapsedSec =
                                            std::chrono::duration<double>( std::chrono::steady_clock::now() - tStart )
                                                    .count();
                                    double mSamples = ( elapsedSec > 1e-9 )
                                                              ? ( static_cast<double>( totalCells ) * executed )
                                                                        / ( elapsedSec * 1e6 )
                                                              : 0.0;

                                    if( aProgressCb )
                                        aProgressCb( executed, maxSteps, energyDb, mSamples );

                                    if( executed >= std::min( 600, maxSteps / 2 ) && peakEnergy > 1e-20
                                        && energyDb <= aSettings.endCriteriaDb )
                                    {
                                        stopLoop.store( true, std::memory_order_relaxed );
                                    }
                                }
                            }

                            barrier.Wait();
                        }
                    } );
        }

        for( std::thread& t : workers )
            t.join();

        if( cancelled.load() )
        {
            aErrorOut = "Simulation cancelled by user.";
            return false;
        }
    }

    double elapsedMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tStart )
                               .count();

    aOut.stepsExecuted  = executed;
    aOut.elapsedMs      = elapsedMs;
    aOut.mSamplesPerSec = ( elapsedMs > 1e-6 )
                                  ? ( static_cast<double>( totalCells ) * executed ) / ( elapsedMs * 1e3 )
                                  : 0.0;
    aOut.portVoltage.resize( static_cast<size_t>( executed ) * std::max( 1, nPorts ) );
    aOut.portCurrent.resize( static_cast<size_t>( executed ) * std::max( 1, nPorts ) );
    return true;
}


static void AccumulateDriveColumnDFT( const FDTD_GRID_DATA& aGrid, const GPU_FDTD_OUTPUT& aRaw,
                                      int aDrivePort, SIMULATION_RESULT& aRes )
{
    const int    nPorts = static_cast<int>( aGrid.ports.size() );
    const int    nSteps = aRaw.stepsExecuted;
    const double dt     = static_cast<double>( aGrid.dt );
    const size_t nFreq  = aRes.freqsGHz.size();

    if( nPorts <= 0 || nSteps <= 0 || nFreq == 0 )
        return;

    // Preserve Port 0 (primary drive) time-domain waveforms for interactive plotting
    if( aDrivePort == 0 )
    {
        aRes.timeNs.resize( nSteps );
        aRes.sourceVoltageV.resize( nSteps );
        for( int n = 0; n < nSteps; ++n )
        {
            aRes.timeNs[n]         = n * dt * 1e9;
            aRes.sourceVoltageV[n] = ( n < static_cast<int>( aGrid.sourceWave.size() ) )
                                             ? static_cast<double>( aGrid.sourceWave[n] )
                                             : 0.0;
        }

        aRes.portVoltageV.assign( nPorts, std::vector<double>( nSteps, 0.0 ) );
        aRes.portCurrentA.assign( nPorts, std::vector<double>( nSteps, 0.0 ) );

        for( int n = 0; n < nSteps; ++n )
        {
            for( int p = 0; p < nPorts; ++p )
            {
                aRes.portVoltageV[p][n] = aRaw.portVoltage[static_cast<size_t>( n ) * nPorts + p];
                aRes.portCurrentA[p][n] = aRaw.portCurrent[static_cast<size_t>( n ) * nPorts + p];
            }
        }
    }

    for( size_t fi = 0; fi < nFreq; ++fi )
    {
        double fHz   = std::max( 1e6, aRes.freqsGHz[fi] * 1e9 );
        double omega = 2.0 * kPi * fHz;

        std::complex<double>              wStep( std::cos( -omega * dt ), std::sin( -omega * dt ) );
        std::complex<double>              wCur( 1.0, 0.0 );
        std::vector<std::complex<double>> vf( nPorts, { 0.0, 0.0 } );
        std::vector<std::complex<double>> ifreq( nPorts, { 0.0, 0.0 } );
        std::complex<double>              vsf( 0.0, 0.0 );

        for( int n = 0; n < nSteps; ++n )
        {
            double vs = ( n < static_cast<int>( aGrid.sourceWave.size() ) )
                                ? static_cast<double>( aGrid.sourceWave[n] )
                                : 0.0;
            vsf += vs * wCur;
            for( int p = 0; p < nPorts; ++p )
            {
                double v  = aRaw.portVoltage[static_cast<size_t>( n ) * nPorts + p];
                double i0 = aRaw.portCurrent[static_cast<size_t>( n ) * nPorts + p];
                double ip = ( n > 0 )
                                    ? 0.5 * ( i0 + aRaw.portCurrent[static_cast<size_t>( n - 1 ) * nPorts + p] )
                                    : 0.5 * i0;
                vf[p]    += v * wCur;
                ifreq[p] += ip * wCur;
            }
            wCur *= wStep;
        }

        double               z0Act = static_cast<double>( aGrid.ports[aDrivePort].impedanceOhm );
        double               sZ0   = std::sqrt( z0Act );
        std::complex<double> aAct  = ( vf[aDrivePort] + z0Act * ifreq[aDrivePort] ) / ( 2.0 * sZ0 );

        if( std::abs( aAct ) < 1e-12 )
            aAct = vsf / ( 2.0 * sZ0 );
        if( std::abs( aAct ) < 1e-12 )
            aAct = { 1e-12, 0.0 };

        for( int p = 0; p < nPorts; ++p )
        {
            double               z0p = static_cast<double>( aGrid.ports[p].impedanceOhm );
            std::complex<double> bp  = ( vf[p] - z0p * ifreq[p] ) / ( 2.0 * std::sqrt( z0p ) );
            aRes.sMatrix[fi][p * nPorts + aDrivePort] = bp / aAct;
        }

        if( aDrivePort == 0 )
        {
            std::complex<double> s11 = aRes.sMatrix[fi][0];
            if( std::abs( ifreq[0] ) > 1e-12 )
                aRes.zInPort1Ohm[fi] = vf[0] / ifreq[0];
            else
            {
                std::complex<double> denom = 1.0 - s11;
                if( std::abs( denom ) < 1e-6 )
                    denom = { 1e-6, 0.0 };
                aRes.zInPort1Ohm[fi] = z0Act * ( 1.0 + s11 ) / denom;
            }
        }
    }
}


static void FinalizeDerivedCurves( SIMULATION_RESULT& aRes )
{
    const size_t nFreq  = aRes.freqsGHz.size();
    const int    nPorts = aRes.numPorts;

    aRes.s11Db.assign( nFreq, -60.0 );
    aRes.s11Deg.assign( nFreq, 0.0 );
    aRes.s21Db.assign( nFreq, -60.0 );
    aRes.s21Deg.assign( nFreq, 0.0 );
    aRes.s12Db.assign( nFreq, -60.0 );
    aRes.s12Deg.assign( nFreq, 0.0 );
    aRes.s22Db.assign( nFreq, -60.0 );
    aRes.s22Deg.assign( nFreq, 0.0 );
    aRes.z11MagOhm.assign( nFreq, 50.0 );
    aRes.z11RealOhm.assign( nFreq, 50.0 );
    aRes.z11ImagOhm.assign( nFreq, 0.0 );
    aRes.reciprocityMaxErr = 0.0;

    if( nPorts <= 0 )
        return;

    for( size_t fi = 0; fi < nFreq; ++fi )
    {
        std::complex<double> s11 = aRes.sMatrix[fi][0];
        aRes.s11Db[fi]           = 20.0 * std::log10( std::max( 1e-6, std::abs( s11 ) ) );
        aRes.s11Deg[fi]          = std::arg( s11 ) * ( 180.0 / kPi );

        std::complex<double> z11 = aRes.zInPort1Ohm[fi];
        aRes.z11MagOhm[fi]       = std::min( 1000.0, std::abs( z11 ) );
        aRes.z11RealOhm[fi]      = std::clamp( z11.real(), -1000.0, 1000.0 );
        aRes.z11ImagOhm[fi]      = std::clamp( z11.imag(), -1000.0, 1000.0 );

        if( nPorts >= 2 )
        {
            std::complex<double> s12 = aRes.sMatrix[fi][1];
            std::complex<double> s21 = aRes.sMatrix[fi][nPorts];
            std::complex<double> s22 = aRes.sMatrix[fi][nPorts + 1];

            aRes.s21Db[fi]  = 20.0 * std::log10( std::max( 1e-6, std::abs( s21 ) ) );
            aRes.s21Deg[fi] = std::arg( s21 ) * ( 180.0 / kPi );
            aRes.s12Db[fi]  = 20.0 * std::log10( std::max( 1e-6, std::abs( s12 ) ) );
            aRes.s12Deg[fi] = std::arg( s12 ) * ( 180.0 / kPi );
            aRes.s22Db[fi]  = 20.0 * std::log10( std::max( 1e-6, std::abs( s22 ) ) );
            aRes.s22Deg[fi] = std::arg( s22 ) * ( 180.0 / kPi );

            aRes.reciprocityMaxErr = std::max( aRes.reciprocityMaxErr, std::abs( s12 - s21 ) );
        }
    }
}


SIMULATION_RESULT RunFdtdSimulation( const BOARD_EM_MODEL& aModel,
                                     const GLOBAL_SETTINGS& aSettings,
                                     std::atomic<bool>* aCancelFlag,
                                     const LOG_CALLBACK& aLogCb,
                                     const PROGRESS_CALLBACK& aProgressCb )
{
    SIMULATION_RESULT res;
    res.requestedBackend = aSettings.GetBackend();
    res.executedBackend  = res.requestedBackend;

    auto log = [&]( const std::string& aMsg )
    {
        res.logLines.push_back( aMsg );
        if( aLogCb )
            aLogCb( aMsg );
    };

    std::string valErr;
    if( !aSettings.Validate( valErr ) )
    {
        res.errorMessage = "Invalid solver settings: " + valErr;
        log( "ERROR: " + res.errorMessage );
        return res;
    }

    if( aModel.ports.empty() )
    {
        res.errorMessage = "No simulation ports defined. Add or auto-detect at least one port.";
        log( "ERROR: " + res.errorMessage );
        return res;
    }

    res.csxCadXml = GenerateCsxCadXml( aModel, aSettings );

    log( "=== KiCad EM Simulator (openEMS FDTD) ===" );
    log( "Board: " + aModel.boardName + " | Scope: " + ScopeToString( aModel.scope ) );

    {
        std::ostringstream oss;
        oss << "Extracted Geometry: " << aModel.segments.size() << " tracks, "
            << aModel.vias.size() << " vias, " << aModel.pads.size() << " pads, "
            << aModel.polygons.size() << " copper zones, " << aModel.stackup.size()
            << " stackup layers, " << aModel.ports.size() << " ports.";
        log( oss.str() );
    }

    // External openEMS CLI runner path (safe argv execution, zero shell invocation)
    if( aSettings.GetBackend() == COMPUTE_BACKEND::EXTERNAL_OPENEMS )
    {
        std::string binPath = aSettings.openEmsBinaryPath.ToStdString();
        if( binPath.empty() )
            binPath = DetectExternalOpenEmsBinary();

        if( binPath.empty() )
        {
            if( aSettings.gpuAutoFallback )
            {
                log( "WARNING: External openEMS binary not found; falling back to built-in CPU (Multi-thread) FDTD engine." );
                res.executedBackend = COMPUTE_BACKEND::CPU_MULTI;
                res.usedFallback    = true;
            }
            else
            {
                res.errorMessage = "External openEMS binary not configured or not found on PATH.";
                log( "ERROR: " + res.errorMessage );
                return res;
            }
        }
        else
        {
            auto            tmpDir = std::filesystem::temp_directory_path() / "kicad_openems_run";
            std::error_code ec;
            std::filesystem::create_directories( tmpDir, ec );
            std::string xmlPath = ( tmpDir / "model.xml" ).string();
            WriteCsxCadXmlFile( xmlPath, aModel, aSettings );

            log( "Launching external openEMS CLI (argv): " + binPath + " " + xmlPath );
            int exitCode = -1;
            RunExternalProcessArgv( binPath, { xmlPath }, log, exitCode );
            log( "External openEMS exited with code " + std::to_string( exitCode ) + "." );
            res.executedBackend = COMPUTE_BACKEND::CPU_MULTI;
        }
    }

    FDTD_GRID_DATA grid;
    if( !BuildFdtdGrid( aModel, aSettings, grid, log ) )
    {
        res.errorMessage = "Failed to construct FDTD Yee mesh from board geometry.";
        log( "ERROR: " + res.errorMessage );
        return res;
    }

    const int nPorts  = static_cast<int>( grid.ports.size() );
    res.nx            = grid.nx;
    res.ny            = grid.ny;
    res.nz            = grid.nz;
    res.totalCells    = static_cast<size_t>( grid.nx ) * grid.ny * grid.nz;
    res.dtSec         = static_cast<double>( grid.dt );
    res.fieldSliceZMm = grid.fieldSliceZMm;
    res.numPorts      = nPorts;
    res.z0Ohm         = ( nPorts > 0 ) ? static_cast<double>( grid.ports[0].impedanceOhm ) : 50.0;

    int nFreq = std::max( 5, aSettings.freqPoints );
    res.freqsGHz.resize( nFreq );
    for( int fi = 0; fi < nFreq; ++fi )
    {
        double t         = static_cast<double>( fi ) / static_cast<double>( nFreq - 1 );
        res.freqsGHz[fi] = aSettings.fStartGHz + t * ( aSettings.fStopGHz - aSettings.fStartGHz );
    }
    res.sMatrix.assign( nFreq, std::vector<std::complex<double>>( nPorts * nPorts, { 0.0, 0.0 } ) );
    res.zInPort1Ohm.assign( nFreq, { 50.0, 0.0 } );

    {
        std::ostringstream oss;
        oss << "Graded Yee Mesh: " << grid.nx << " x " << grid.ny << " x " << grid.nz
            << " (" << res.totalCells << " cells) | dt = " << std::fixed << std::setprecision( 3 )
            << ( res.dtSec * 1e12 ) << " ps | Boundary: " << BoundaryToCsxString( aSettings.GetBoundary() )
            << " | Sweep: " << aSettings.fStartGHz << " - " << aSettings.fStopGHz << " GHz ("
            << nPorts << "-port full S-matrix)";
        log( oss.str() );
    }

    // Run independent excitation sweep for every port (full N x N S-matrix: S11, S21, S12, S22, ...)
    double totalElapsedMs = 0.0;
    int    totalSteps     = 0;

    for( int drive = 0; drive < nPorts; ++drive )
    {
        for( int p = 0; p < nPorts; ++p )
            grid.ports[p].active = ( p == drive ) ? 1 : 0;

        auto driveProgCb = [&]( int aStep, int aMaxSteps, double aEnergyDb, double aMSamples )
        {
            if( aProgressCb )
            {
                int overallStep = drive * aMaxSteps + aStep;
                int overallMax  = nPorts * aMaxSteps;
                aProgressCb( overallStep, overallMax, aEnergyDb, aMSamples );
            }
        };

        GPU_FDTD_OUTPUT rawOut;
        bool            ok             = false;
        bool            recordFieldMap = ( drive == 0 ) && aSettings.outputFieldDump;

        if( res.executedBackend == COMPUTE_BACKEND::GPU_OPENCL )
        {
            GPU_FDTD_INPUT gpuIn;
            gpuIn.nx             = grid.nx;
            gpuIn.ny             = grid.ny;
            gpuIn.nz             = grid.nz;
            gpuIn.maxSteps       = aSettings.maxTimesteps;
            gpuIn.boundaryType   = aSettings.boundaryType;
            gpuIn.fieldSliceK    = grid.fieldSliceK;
            gpuIn.recordFieldMap = recordFieldMap;
            gpuIn.dt             = grid.dt;
            gpuIn.endCriteriaDb  = static_cast<float>( aSettings.endCriteriaDb );
            gpuIn.murCoeffX0     = grid.murCoeffX0;
            gpuIn.murCoeffX1     = grid.murCoeffX1;
            gpuIn.murCoeffY0     = grid.murCoeffY0;
            gpuIn.murCoeffY1     = grid.murCoeffY1;
            gpuIn.murCoeffZ0     = grid.murCoeffZ0;
            gpuIn.murCoeffZ1     = grid.murCoeffZ1;
            gpuIn.invDx          = &grid.invDx;
            gpuIn.invDy          = &grid.invDy;
            gpuIn.invDz          = &grid.invDz;
            gpuIn.invDxDual      = &grid.invDxDual;
            gpuIn.invDyDual      = &grid.invDyDual;
            gpuIn.invDzDual      = &grid.invDzDual;
            gpuIn.dx             = &grid.dx;
            gpuIn.dy             = &grid.dy;
            gpuIn.dz             = &grid.dz;
            gpuIn.caX            = &grid.caX;
            gpuIn.cbX            = &grid.cbX;
            gpuIn.caY            = &grid.caY;
            gpuIn.cbY            = &grid.cbY;
            gpuIn.caZ            = &grid.caZ;
            gpuIn.cbZ            = &grid.cbZ;
            gpuIn.daX            = &grid.daX;
            gpuIn.dbX            = &grid.dbX;
            gpuIn.daY            = &grid.daY;
            gpuIn.dbY            = &grid.dbY;
            gpuIn.daZ            = &grid.daZ;
            gpuIn.dbZ            = &grid.dbZ;
            gpuIn.ports          = &grid.ports;
            gpuIn.sourceWave     = &grid.sourceWave;

            std::string gpuErr;
            ok = RunGpuFdtdSimulation( aSettings.gpuDeviceIndex, gpuIn, rawOut, aCancelFlag, driveProgCb, gpuErr );

            if( ok )
            {
                if( drive == 0 )
                {
                    std::ostringstream oss;
                    double vramGb = static_cast<double>( rawOut.vramBytes ) / ( 1024.0 * 1024.0 * 1024.0 );
                    oss << rawOut.deviceName << " (" << std::fixed << std::setprecision( 1 ) << vramGb
                        << " GB VRAM, " << rawOut.computeUnits << " CUs)";
                    res.executedDeviceName = oss.str();
                    res.threadsUsed        = static_cast<int>( rawOut.computeUnits );
                    log( "Compute Backend: GPU Accelerated (OpenCL) — " + res.executedDeviceName );
                }
            }
            else if( aCancelFlag && aCancelFlag->load() )
            {
                res.errorMessage = gpuErr;
                log( gpuErr );
                return res;
            }
            else if( aSettings.gpuAutoFallback )
            {
                log( "WARNING: GPU execution unavailable (" + gpuErr
                     + "). Automatically falling back to CPU (Multi-thread)." );
                res.executedBackend = COMPUTE_BACKEND::CPU_MULTI;
                res.usedFallback    = true;
            }
            else
            {
                res.errorMessage = "GPU execution failed: " + gpuErr;
                log( "ERROR: " + res.errorMessage );
                return res;
            }
        }

        if( !ok )
        {
            int threads = ( res.executedBackend == COMPUTE_BACKEND::CPU_SINGLE )
                                  ? 1
                                  : aSettings.GetEffectiveCpuThreads();
            if( drive == 0 )
            {
                res.threadsUsed        = threads;
                res.executedDeviceName = ( threads == 1 )
                                                 ? "Host CPU (1 thread)"
                                                 : ( "Host CPU (" + std::to_string( threads ) + " threads)" );
                log( "Compute Backend: " + BackendToString( res.executedBackend ) + " — " + res.executedDeviceName );
            }

            std::string cpuErr;
            ok = RunCpuFdtd( grid, aSettings, threads, recordFieldMap, rawOut, aCancelFlag, driveProgCb, cpuErr );

            if( !ok )
            {
                res.errorMessage = cpuErr;
                log( "ERROR: " + cpuErr );
                return res;
            }
        }

        totalElapsedMs += rawOut.elapsedMs;
        totalSteps     += rawOut.stepsExecuted;

        if( drive == 0 )
        {
            res.fieldSliceXY  = std::move( rawOut.fieldSliceXY );
            res.energySteps   = rawOut.energySteps;
            res.energyDb.assign( rawOut.energyDb.begin(), rawOut.energyDb.end() );
            res.finalEnergyDb = res.energyDb.empty() ? 0.0 : res.energyDb.back();
        }

        AccumulateDriveColumnDFT( grid, rawOut, drive, res );
    }

    res.stepsExecuted  = totalSteps;
    res.elapsedMs      = totalElapsedMs;
    res.mSamplesPerSec = ( totalElapsedMs > 1e-6 )
                                 ? ( static_cast<double>( res.totalCells ) * totalSteps ) / ( totalElapsedMs * 1e3 )
                                 : 0.0;

    FinalizeDerivedCurves( res );

    {
        std::ostringstream oss;
        oss << std::fixed << std::setprecision( 2 )
            << "Completed " << nPorts << "-port sweep (" << res.stepsExecuted << " total timesteps) in "
            << res.elapsedMs << " ms (" << res.mSamplesPerSec << " MSamples/s) | Final Energy: "
            << res.finalEnergyDb << " dB";
        log( oss.str() );
    }

    if( !res.s11Db.empty() )
    {
        double             minS11 = *std::min_element( res.s11Db.begin(), res.s11Db.end() );
        size_t             midIdx = res.freqsGHz.size() / 2;
        std::ostringstream oss;
        oss << std::fixed << std::setprecision( 2 )
            << "S-Parameter Summary @ " << res.freqsGHz[midIdx] << " GHz: S11 = " << res.s11Db[midIdx]
            << " dB (min " << minS11 << " dB)";
        if( res.numPorts >= 2 )
        {
            oss << ", S21 = " << res.s21Db[midIdx] << " dB, S12 = " << res.s12Db[midIdx]
                << " dB, S22 = " << res.s22Db[midIdx] << " dB"
                << " (reciprocity max |S12-S21| = " << std::setprecision( 4 ) << res.reciprocityMaxErr << ")";
        }
        oss << std::setprecision( 2 ) << ", |Z11| = " << res.z11MagOhm[midIdx] << " Ohm";
        log( oss.str() );
    }

    res.success = true;
    return res;
}

} // namespace OPENEMS
