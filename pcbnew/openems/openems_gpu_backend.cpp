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

#include "openems_gpu_backend.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace OPENEMS
{

// Minimal OpenCL 1.2 C ABI definitions so KiCad has zero build-time OpenCL SDK dependency.
namespace CL
{
using cl_int                      = int32_t;
using cl_uint                     = uint32_t;
using cl_ulong                    = uint64_t;
using cl_bool                     = uint32_t;
using cl_bitfield                 = uint64_t;
using cl_device_type              = cl_bitfield;
using cl_mem_flags                = cl_bitfield;
using cl_platform_info            = cl_uint;
using cl_device_info              = cl_uint;
using cl_program_build_info       = cl_uint;
using cl_command_queue_properties = cl_bitfield;

struct _cl_platform_id;
struct _cl_device_id;
struct _cl_context;
struct _cl_command_queue;
struct _cl_mem;
struct _cl_program;
struct _cl_kernel;
struct _cl_event;

using cl_platform_id   = _cl_platform_id*;
using cl_device_id     = _cl_device_id*;
using cl_context       = _cl_context*;
using cl_command_queue = _cl_command_queue*;
using cl_mem           = _cl_mem*;
using cl_program       = _cl_program*;
using cl_kernel        = _cl_kernel*;
using cl_event         = _cl_event*;

constexpr cl_int  CL_SUCCESS = 0;
constexpr cl_bool CL_TRUE    = 1;

constexpr cl_device_type CL_DEVICE_TYPE_GPU = ( 1ULL << 2 );

constexpr cl_platform_info CL_PLATFORM_NAME = 0x0902;

constexpr cl_device_info CL_DEVICE_MAX_COMPUTE_UNITS   = 0x1002;
constexpr cl_device_info CL_DEVICE_MAX_WORK_GROUP_SIZE = 0x1004;
constexpr cl_device_info CL_DEVICE_GLOBAL_MEM_SIZE     = 0x101F;
constexpr cl_device_info CL_DEVICE_NAME                = 0x102B;
constexpr cl_device_info CL_DEVICE_VENDOR              = 0x102C;
constexpr cl_device_info CL_DRIVER_VERSION             = 0x102D;

constexpr cl_program_build_info CL_PROGRAM_BUILD_LOG = 0x1183;

constexpr cl_mem_flags CL_MEM_READ_WRITE    = ( 1ULL << 0 );
constexpr cl_mem_flags CL_MEM_READ_ONLY     = ( 1ULL << 2 );
constexpr cl_mem_flags CL_MEM_COPY_HOST_PTR = ( 1ULL << 5 );

using fn_clGetPlatformIDs = cl_int ( * )( cl_uint, cl_platform_id*, cl_uint* );
using fn_clGetPlatformInfo = cl_int ( * )( cl_platform_id, cl_platform_info, size_t, void*, size_t* );
using fn_clGetDeviceIDs = cl_int ( * )( cl_platform_id, cl_device_type, cl_uint, cl_device_id*, cl_uint* );
using fn_clGetDeviceInfo = cl_int ( * )( cl_device_id, cl_device_info, size_t, void*, size_t* );
using fn_clCreateContext = cl_context ( * )( const intptr_t*, cl_uint, const cl_device_id*,
                                             void ( * )( const char*, const void*, size_t, void* ),
                                             void*, cl_int* );
using fn_clReleaseContext = cl_int ( * )( cl_context );
using fn_clCreateCommandQueue = cl_command_queue ( * )( cl_context, cl_device_id,
                                                        cl_command_queue_properties, cl_int* );
using fn_clReleaseCommandQueue = cl_int ( * )( cl_command_queue );
using fn_clCreateBuffer = cl_mem ( * )( cl_context, cl_mem_flags, size_t, void*, cl_int* );
using fn_clReleaseMemObject = cl_int ( * )( cl_mem );
using fn_clCreateProgramWithSource = cl_program ( * )( cl_context, cl_uint, const char**,
                                                       const size_t*, cl_int* );
using fn_clBuildProgram = cl_int ( * )( cl_program, cl_uint, const cl_device_id*, const char*,
                                        void ( * )( cl_program, void* ), void* );
using fn_clGetProgramBuildInfo = cl_int ( * )( cl_program, cl_device_id, cl_program_build_info,
                                               size_t, void*, size_t* );
using fn_clReleaseProgram = cl_int ( * )( cl_program );
using fn_clCreateKernel = cl_kernel ( * )( cl_program, const char*, cl_int* );
using fn_clReleaseKernel = cl_int ( * )( cl_kernel );
using fn_clSetKernelArg = cl_int ( * )( cl_kernel, cl_uint, size_t, const void* );
using fn_clEnqueueNDRangeKernel = cl_int ( * )( cl_command_queue, cl_kernel, cl_uint, const size_t*,
                                                const size_t*, const size_t*, cl_uint,
                                                const cl_event*, cl_event* );
using fn_clEnqueueReadBuffer = cl_int ( * )( cl_command_queue, cl_mem, cl_bool, size_t, size_t,
                                             void*, cl_uint, const cl_event*, cl_event* );
using fn_clEnqueueWriteBuffer = cl_int ( * )( cl_command_queue, cl_mem, cl_bool, size_t, size_t,
                                              const void*, cl_uint, const cl_event*, cl_event* );
using fn_clEnqueueFillBuffer = cl_int ( * )( cl_command_queue, cl_mem, const void*, size_t,
                                             size_t, size_t, cl_uint, const cl_event*, cl_event* );
using fn_clFinish = cl_int ( * )( cl_command_queue );

struct API
{
    void* handle = nullptr;
    bool  loaded = false;

    fn_clGetPlatformIDs          GetPlatformIDs          = nullptr;
    fn_clGetPlatformInfo         GetPlatformInfo         = nullptr;
    fn_clGetDeviceIDs            GetDeviceIDs            = nullptr;
    fn_clGetDeviceInfo           GetDeviceInfo           = nullptr;
    fn_clCreateContext           CreateContext           = nullptr;
    fn_clReleaseContext          ReleaseContext          = nullptr;
    fn_clCreateCommandQueue      CreateCommandQueue      = nullptr;
    fn_clReleaseCommandQueue     ReleaseCommandQueue     = nullptr;
    fn_clCreateBuffer            CreateBuffer            = nullptr;
    fn_clReleaseMemObject        ReleaseMemObject        = nullptr;
    fn_clCreateProgramWithSource CreateProgramWithSource = nullptr;
    fn_clBuildProgram            BuildProgram            = nullptr;
    fn_clGetProgramBuildInfo     GetProgramBuildInfo     = nullptr;
    fn_clReleaseProgram          ReleaseProgram          = nullptr;
    fn_clCreateKernel            CreateKernel            = nullptr;
    fn_clReleaseKernel           ReleaseKernel           = nullptr;
    fn_clSetKernelArg            SetKernelArg            = nullptr;
    fn_clEnqueueNDRangeKernel    EnqueueNDRangeKernel    = nullptr;
    fn_clEnqueueReadBuffer       EnqueueReadBuffer       = nullptr;
    fn_clEnqueueWriteBuffer      EnqueueWriteBuffer      = nullptr;
    fn_clEnqueueFillBuffer       EnqueueFillBuffer       = nullptr;
    fn_clFinish                  Finish                  = nullptr;

    static void* OpenLib()
    {
#ifdef _WIN32
        return LoadLibraryA( "OpenCL.dll" );
#elif defined( __APPLE__ )
        return dlopen( "/System/Library/Frameworks/OpenCL.framework/OpenCL", RTLD_LAZY );
#else
        void* h = dlopen( "libOpenCL.so.1", RTLD_LAZY );
        if( !h )
            h = dlopen( "libOpenCL.so", RTLD_LAZY );
        return h;
#endif
    }

    template <typename T>
    bool LoadSym( T& aFn, const char* aName )
    {
#ifdef _WIN32
        aFn = reinterpret_cast<T>( GetProcAddress( static_cast<HMODULE>( handle ), aName ) );
#else
        aFn = reinterpret_cast<T>( dlsym( handle, aName ) );
#endif
        return aFn != nullptr;
    }

    static const API& Get()
    {
        static API            instance;
        static std::once_flag once;

        std::call_once( once,
                        []()
                        {
                            instance.handle = OpenLib();
                            if( !instance.handle )
                                return;

                            bool ok = true;
                            ok &= instance.LoadSym( instance.GetPlatformIDs, "clGetPlatformIDs" );
                            ok &= instance.LoadSym( instance.GetPlatformInfo, "clGetPlatformInfo" );
                            ok &= instance.LoadSym( instance.GetDeviceIDs, "clGetDeviceIDs" );
                            ok &= instance.LoadSym( instance.GetDeviceInfo, "clGetDeviceInfo" );
                            ok &= instance.LoadSym( instance.CreateContext, "clCreateContext" );
                            ok &= instance.LoadSym( instance.ReleaseContext, "clReleaseContext" );
                            ok &= instance.LoadSym( instance.CreateCommandQueue, "clCreateCommandQueue" );
                            ok &= instance.LoadSym( instance.ReleaseCommandQueue, "clReleaseCommandQueue" );
                            ok &= instance.LoadSym( instance.CreateBuffer, "clCreateBuffer" );
                            ok &= instance.LoadSym( instance.ReleaseMemObject, "clReleaseMemObject" );
                            ok &= instance.LoadSym( instance.CreateProgramWithSource, "clCreateProgramWithSource" );
                            ok &= instance.LoadSym( instance.BuildProgram, "clBuildProgram" );
                            ok &= instance.LoadSym( instance.GetProgramBuildInfo, "clGetProgramBuildInfo" );
                            ok &= instance.LoadSym( instance.ReleaseProgram, "clReleaseProgram" );
                            ok &= instance.LoadSym( instance.CreateKernel, "clCreateKernel" );
                            ok &= instance.LoadSym( instance.ReleaseKernel, "clReleaseKernel" );
                            ok &= instance.LoadSym( instance.SetKernelArg, "clSetKernelArg" );
                            ok &= instance.LoadSym( instance.EnqueueNDRangeKernel, "clEnqueueNDRangeKernel" );
                            ok &= instance.LoadSym( instance.EnqueueReadBuffer, "clEnqueueReadBuffer" );
                            ok &= instance.LoadSym( instance.EnqueueWriteBuffer, "clEnqueueWriteBuffer" );
                            ok &= instance.LoadSym( instance.EnqueueFillBuffer, "clEnqueueFillBuffer" );
                            ok &= instance.LoadSym( instance.Finish, "clFinish" );
                            instance.loaded = ok;
                        } );

        return instance;
    }
};

static std::string QueryPlatformString( const API& aApi, cl_platform_id aPlat, cl_platform_info aParam )
{
    size_t sz = 0;

    if( aApi.GetPlatformInfo( aPlat, aParam, 0, nullptr, &sz ) != CL_SUCCESS || sz == 0 )
        return {};

    std::string buf( sz, '\0' );
    aApi.GetPlatformInfo( aPlat, aParam, sz, buf.data(), nullptr );

    while( !buf.empty() && buf.back() == '\0' )
        buf.pop_back();

    return buf;
}

static std::string QueryDeviceString( const API& aApi, cl_device_id aDev, cl_device_info aParam )
{
    size_t sz = 0;

    if( aApi.GetDeviceInfo( aDev, aParam, 0, nullptr, &sz ) != CL_SUCCESS || sz == 0 )
        return {};

    std::string buf( sz, '\0' );
    aApi.GetDeviceInfo( aDev, aParam, sz, buf.data(), nullptr );

    while( !buf.empty() && buf.back() == '\0' )
        buf.pop_back();

    return buf;
}

} // namespace CL


std::string GPU_DEVICE_INFO::FormatDisplayLabel() const
{
    std::ostringstream oss;
    double             vramGb = static_cast<double>( vramBytes ) / ( 1024.0 * 1024.0 * 1024.0 );
    oss << deviceName << " (" << std::fixed << std::setprecision( 1 ) << vramGb << " GB VRAM, "
        << computeUnits << " CUs)";
    return oss.str();
}


std::vector<GPU_DEVICE_INFO> EnumerateGpuDevices()
{
    std::vector<GPU_DEVICE_INFO> result;
    const CL::API&               api = CL::API::Get();

    if( !api.loaded )
        return result;

    CL::cl_uint numPlatforms = 0;

    if( api.GetPlatformIDs( 0, nullptr, &numPlatforms ) != CL::CL_SUCCESS || numPlatforms == 0 )
        return result;

    std::vector<CL::cl_platform_id> platforms( numPlatforms );
    api.GetPlatformIDs( numPlatforms, platforms.data(), nullptr );

    for( CL::cl_uint pi = 0; pi < numPlatforms; ++pi )
    {
        CL::cl_uint numDevs = 0;

        if( api.GetDeviceIDs( platforms[pi], CL::CL_DEVICE_TYPE_GPU, 0, nullptr, &numDevs )
                    != CL::CL_SUCCESS
            || numDevs == 0 )
        {
            continue;
        }

        std::vector<CL::cl_device_id> devs( numDevs );
        api.GetDeviceIDs( platforms[pi], CL::CL_DEVICE_TYPE_GPU, numDevs, devs.data(), nullptr );

        std::string platName = CL::QueryPlatformString( api, platforms[pi], CL::CL_PLATFORM_NAME );

        for( CL::cl_uint di = 0; di < numDevs; ++di )
        {
            GPU_DEVICE_INFO info;
            info.platformIndex = static_cast<int>( pi );
            info.deviceIndex   = static_cast<int>( di );
            info.platformName  = platName;
            info.deviceName    = CL::QueryDeviceString( api, devs[di], CL::CL_DEVICE_NAME );
            info.vendorName    = CL::QueryDeviceString( api, devs[di], CL::CL_DEVICE_VENDOR );
            info.driverVersion = CL::QueryDeviceString( api, devs[di], CL::CL_DRIVER_VERSION );

            CL::cl_ulong memBytes = 0;
            CL::cl_uint  cus      = 0;
            size_t       wg       = 0;
            api.GetDeviceInfo( devs[di], CL::CL_DEVICE_GLOBAL_MEM_SIZE, sizeof( memBytes ), &memBytes, nullptr );
            api.GetDeviceInfo( devs[di], CL::CL_DEVICE_MAX_COMPUTE_UNITS, sizeof( cus ), &cus, nullptr );
            api.GetDeviceInfo( devs[di], CL::CL_DEVICE_MAX_WORK_GROUP_SIZE, sizeof( wg ), &wg, nullptr );

            info.vramBytes        = memBytes;
            info.computeUnits     = cus;
            info.maxWorkGroupSize = static_cast<uint64_t>( wg );
            result.push_back( std::move( info ) );
        }
    }

    return result;
}


// OpenCL C 3D Non-uniform Rectilinear Yee FDTD Kernels + 1st-Order Mur ABC.
// Algebraically identical to the CPU single/multi-threaded Yee implementation.
static const char* kOpenClFdtdKernelSource = R"CLC(
#define IDX(i, j, k, nx, ny) (((k) * (ny) + (j)) * (nx) + (i))

typedef struct {
    int   i0;
    int   i1;
    int   j0;
    int   j1;
    int   k0;
    int   k1;
    int   kMid;
    int   active;
    float impedanceOhm;
    float areaM2;
    float heightM;
    float invCellCountXY;
} PortDesc;

__kernel void fdtd_update_h(
    const int nx, const int ny, const int nz,
    __global const float* restrict Ex,
    __global const float* restrict Ey,
    __global const float* restrict Ez,
    __global float* restrict Hx,
    __global float* restrict Hy,
    __global float* restrict Hz,
    __global const float* restrict daX,
    __global const float* restrict dbX,
    __global const float* restrict daY,
    __global const float* restrict dbY,
    __global const float* restrict daZ,
    __global const float* restrict dbZ,
    __global const float* restrict invDx,
    __global const float* restrict invDy,
    __global const float* restrict invDz )
{
    const int i = get_global_id(0);
    const int j = get_global_id(1);
    const int k = get_global_id(2);

    if (i >= nx - 1 || j >= ny - 1 || k >= nz - 1)
        return;

    const int id   = IDX(i, j, k, nx, ny);
    const int idXp = id + 1;
    const int idYp = id + nx;
    const int idZp = id + nx * ny;

    const float ez0 = Ez[id];
    const float ey0 = Ey[id];
    const float ex0 = Ex[id];

    const float curlEx = (Ez[idYp] - ez0) * invDy[j] - (Ey[idZp] - ey0) * invDz[k];
    const float curlEy = (Ex[idZp] - ex0) * invDz[k] - (Ez[idXp] - ez0) * invDx[i];
    const float curlEz = (Ey[idXp] - ey0) * invDx[i] - (Ex[idYp] - ex0) * invDy[j];

    Hx[id] = daX[id] * Hx[id] - dbX[id] * curlEx;
    Hy[id] = daY[id] * Hy[id] - dbY[id] * curlEy;
    Hz[id] = daZ[id] * Hz[id] - dbZ[id] * curlEz;
}

__kernel void fdtd_mur_save(
    const int nx, const int ny, const int nz,
    __global const float* restrict Ex,
    __global const float* restrict Ey,
    __global const float* restrict Ez,
    __global float* restrict murX0Ey, __global float* restrict murX0Ez,
    __global float* restrict murX1Ey, __global float* restrict murX1Ez,
    __global float* restrict murY0Ex, __global float* restrict murY0Ez,
    __global float* restrict murY1Ex, __global float* restrict murY1Ez,
    __global float* restrict murZ0Ex, __global float* restrict murZ0Ey,
    __global float* restrict murZ1Ex, __global float* restrict murZ1Ey )
{
    const int u = get_global_id(0);
    const int v = get_global_id(1);

    if (u < ny && v < nz) {
        const int off = v * ny + u;
        murX0Ey[off] = Ey[IDX(1, u, v, nx, ny)];
        murX0Ez[off] = Ez[IDX(1, u, v, nx, ny)];
        murX1Ey[off] = Ey[IDX(nx - 2, u, v, nx, ny)];
        murX1Ez[off] = Ez[IDX(nx - 2, u, v, nx, ny)];
    }

    if (u < nx && v < nz) {
        const int off = v * nx + u;
        murY0Ex[off] = Ex[IDX(u, 1, v, nx, ny)];
        murY0Ez[off] = Ez[IDX(u, 1, v, nx, ny)];
        murY1Ex[off] = Ex[IDX(u, ny - 2, v, nx, ny)];
        murY1Ez[off] = Ez[IDX(u, ny - 2, v, nx, ny)];
    }

    if (u < nx && v < ny) {
        const int off = v * nx + u;
        murZ0Ex[off] = Ex[IDX(u, v, 1, nx, ny)];
        murZ0Ey[off] = Ey[IDX(u, v, 1, nx, ny)];
        murZ1Ex[off] = Ex[IDX(u, v, nz - 2, nx, ny)];
        murZ1Ey[off] = Ey[IDX(u, v, nz - 2, nx, ny)];
    }
}

__kernel void fdtd_update_e(
    const int nx, const int ny, const int nz,
    __global float* restrict Ex,
    __global float* restrict Ey,
    __global float* restrict Ez,
    __global const float* restrict Hx,
    __global const float* restrict Hy,
    __global const float* restrict Hz,
    __global const float* restrict caX,
    __global const float* restrict cbX,
    __global const float* restrict caY,
    __global const float* restrict cbY,
    __global const float* restrict caZ,
    __global const float* restrict cbZ,
    __global const float* restrict invDxDual,
    __global const float* restrict invDyDual,
    __global const float* restrict invDzDual )
{
    const int i = get_global_id(0);
    const int j = get_global_id(1);
    const int k = get_global_id(2);

    if (i >= nx - 1 || j >= ny - 1 || k >= nz - 1)
        return;

    const int id   = IDX(i, j, k, nx, ny);
    const int idXm = id - 1;
    const int idYm = id - nx;
    const int idZm = id - nx * ny;

    const float hx0 = Hx[id];
    const float hy0 = Hy[id];
    const float hz0 = Hz[id];

    if (j > 0 && k > 0) {
        const float curlHx = (hz0 - Hz[idYm]) * invDyDual[j] - (hy0 - Hy[idZm]) * invDzDual[k];
        Ex[id] = caX[id] * Ex[id] + cbX[id] * curlHx;
    }

    if (i > 0 && k > 0) {
        const float curlHy = (hx0 - Hx[idZm]) * invDzDual[k] - (hz0 - Hz[idXm]) * invDxDual[i];
        Ey[id] = caY[id] * Ey[id] + cbY[id] * curlHy;
    }

    if (i > 0 && j > 0) {
        const float curlHz = (hy0 - Hy[idXm]) * invDxDual[i] - (hx0 - Hx[idYm]) * invDyDual[j];
        Ez[id] = caZ[id] * Ez[id] + cbZ[id] * curlHz;
    }
}

__kernel void fdtd_mur_apply(
    const int nx, const int ny, const int nz,
    const float cX0, const float cX1,
    const float cY0, const float cY1,
    const float cZ0, const float cZ1,
    __global float* restrict Ex,
    __global float* restrict Ey,
    __global float* restrict Ez,
    __global const float* restrict murX0Ey, __global const float* restrict murX0Ez,
    __global const float* restrict murX1Ey, __global const float* restrict murX1Ez,
    __global const float* restrict murY0Ex, __global const float* restrict murY0Ez,
    __global const float* restrict murY1Ex, __global const float* restrict murY1Ez,
    __global const float* restrict murZ0Ex, __global const float* restrict murZ0Ey,
    __global const float* restrict murZ1Ex, __global const float* restrict murZ1Ey )
{
    const int u = get_global_id(0);
    const int v = get_global_id(1);

    if (u > 0 && u < ny - 1 && v > 0 && v < nz - 1) {
        const int off = v * ny + u;
        const int b0  = IDX(0, u, v, nx, ny);
        const int i0  = IDX(1, u, v, nx, ny);
        Ey[b0] = murX0Ey[off] + cX0 * (Ey[i0] - Ey[b0]);
        Ez[b0] = murX0Ez[off] + cX0 * (Ez[i0] - Ez[b0]);

        const int b1  = IDX(nx - 1, u, v, nx, ny);
        const int i1  = IDX(nx - 2, u, v, nx, ny);
        Ey[b1] = murX1Ey[off] + cX1 * (Ey[i1] - Ey[b1]);
        Ez[b1] = murX1Ez[off] + cX1 * (Ez[i1] - Ez[b1]);
    }

    if (u > 0 && u < nx - 1 && v > 0 && v < nz - 1) {
        const int off = v * nx + u;
        const int b0  = IDX(u, 0, v, nx, ny);
        const int i0  = IDX(u, 1, v, nx, ny);
        Ex[b0] = murY0Ex[off] + cY0 * (Ex[i0] - Ex[b0]);
        Ez[b0] = murY0Ez[off] + cY0 * (Ez[i0] - Ez[b0]);

        const int b1  = IDX(u, ny - 1, v, nx, ny);
        const int i1  = IDX(u, ny - 2, v, nx, ny);
        Ex[b1] = murY1Ex[off] + cY1 * (Ex[i1] - Ex[b1]);
        Ez[b1] = murY1Ez[off] + cY1 * (Ez[i1] - Ez[b1]);
    }

    if (u > 0 && u < nx - 1 && v > 0 && v < ny - 1) {
        const int off = v * nx + u;
        const int b0  = IDX(u, v, 0, nx, ny);
        const int i0  = IDX(u, v, 1, nx, ny);
        Ex[b0] = murZ0Ex[off] + cZ0 * (Ex[i0] - Ex[b0]);
        Ey[b0] = murZ0Ey[off] + cZ0 * (Ey[i0] - Ey[b0]);

        const int b1  = IDX(u, v, nz - 1, nx, ny);
        const int i1  = IDX(u, v, nz - 2, nx, ny);
        Ex[b1] = murZ1Ex[off] + cZ1 * (Ex[i1] - Ex[b1]);
        Ey[b1] = murZ1Ey[off] + cZ1 * (Ey[i1] - Ey[b1]);
    }
}

__kernel void fdtd_apply_ports_and_probe(
    const int nx, const int ny, const int nz,
    const int nPorts,
    const int step,
    const float vSrc,
    __global float* restrict Ez,
    __global const float* restrict cbZ,
    __global const float* restrict Hx,
    __global const float* restrict Hy,
    __global const float* restrict invDxDual,
    __global const float* restrict invDyDual,
    __global const float* restrict dz,
    __global const PortDesc* restrict ports,
    __global float* restrict portV,
    __global float* restrict portI )
{
    const int p = get_global_id(0);
    if (p >= nPorts)
        return;

    const PortDesc pd = ports[p];

    if (pd.active != 0 && vSrc != 0.0f) {
        const float jImp = vSrc / (pd.impedanceOhm * pd.areaM2);
        for (int k = pd.k0; k < pd.k1; ++k) {
            for (int j = pd.j0; j <= pd.j1; ++j) {
                for (int i = pd.i0; i <= pd.i1; ++i) {
                    const int id = IDX(i, j, k, nx, ny);
                    Ez[id] -= cbZ[id] * jImp;
                }
            }
        }
    }

    float vSum = 0.0f;
    for (int j = pd.j0; j <= pd.j1; ++j) {
        for (int i = pd.i0; i <= pd.i1; ++i) {
            float vCol = 0.0f;
            for (int k = pd.k0; k < pd.k1; ++k) {
                vCol -= Ez[IDX(i, j, k, nx, ny)] * dz[k];
            }
            vSum += vCol;
        }
    }
    const float vPort = vSum * pd.invCellCountXY;

    float iLoop = 0.0f;
    const int km = pd.kMid;
    const int jm = max(pd.j0 - 1, 0);
    const int jp = min(pd.j1, ny - 2);
    const int im = max(pd.i0 - 1, 0);
    const int ip = min(pd.i1, nx - 2);

    for (int i = pd.i0; i <= pd.i1; ++i) {
        const float w = 1.0f / invDxDual[i];
        iLoop += Hx[IDX(i, jm, km, nx, ny)] * w;
        iLoop -= Hx[IDX(i, jp, km, nx, ny)] * w;
    }
    for (int j = pd.j0; j <= pd.j1; ++j) {
        const float w = 1.0f / invDyDual[j];
        iLoop += Hy[IDX(ip, j, km, nx, ny)] * w;
        iLoop -= Hy[IDX(im, j, km, nx, ny)] * w;
    }

    portV[step * nPorts + p] = vPort;
    portI[step * nPorts + p] = iLoop;
}

__kernel void fdtd_accumulate_field_slice(
    const int nx, const int ny, const int kSlice,
    __global const float* restrict Ex,
    __global const float* restrict Ey,
    __global const float* restrict Ez,
    __global float* restrict fieldMapXY )
{
    const int i = get_global_id(0);
    const int j = get_global_id(1);
    if (i >= nx || j >= ny)
        return;

    const int id  = IDX(i, j, kSlice, nx, ny);
    const int out = j * nx + i;
    const float ex = Ex[id];
    const float ey = Ey[id];
    const float ez = Ez[id];
    const float mag = sqrt(ex * ex + ey * ey + ez * ez);
    if (mag > fieldMapXY[out])
        fieldMapXY[out] = mag;
}

__kernel void fdtd_reduce_energy(
    const int totalCells,
    __global const float* restrict Ex,
    __global const float* restrict Ey,
    __global const float* restrict Ez,
    __global float* restrict partialSums,
    __local float* lmem )
{
    const int gid = get_global_id(0);
    const int lid = get_local_id(0);
    const int lsz = get_local_size(0);

    float sum = 0.0f;
    for (int idx = gid; idx < totalCells; idx += get_global_size(0)) {
        const float ex = Ex[idx];
        const float ey = Ey[idx];
        const float ez = Ez[idx];
        sum += ex * ex + ey * ey + ez * ez;
    }

    lmem[lid] = sum;
    barrier(CLK_LOCAL_MEM_FENCE);

    for (int stride = lsz / 2; stride > 0; stride >>= 1) {
        if (lid < stride)
            lmem[lid] += lmem[lid + stride];
        barrier(CLK_LOCAL_MEM_FENCE);
    }

    if (lid == 0)
        partialSums[get_group_id(0)] = lmem[0];
}
)CLC";


struct CACHED_CL_PIPELINE
{
    CL::cl_context       ctx         = nullptr;
    CL::cl_command_queue queue       = nullptr;
    CL::cl_program       prog        = nullptr;
    CL::cl_kernel        kUpdateH    = nullptr;
    CL::cl_kernel        kMurSave    = nullptr;
    CL::cl_kernel        kUpdateE    = nullptr;
    CL::cl_kernel        kMurApply   = nullptr;
    CL::cl_kernel        kPorts      = nullptr;
    CL::cl_kernel        kFieldSlice = nullptr;
    CL::cl_kernel        kReduceEng  = nullptr;

    void Release( const CL::API& aApi )
    {
        if( kReduceEng )  aApi.ReleaseKernel( kReduceEng );
        if( kFieldSlice ) aApi.ReleaseKernel( kFieldSlice );
        if( kPorts )      aApi.ReleaseKernel( kPorts );
        if( kMurApply )   aApi.ReleaseKernel( kMurApply );
        if( kUpdateE )    aApi.ReleaseKernel( kUpdateE );
        if( kMurSave )    aApi.ReleaseKernel( kMurSave );
        if( kUpdateH )    aApi.ReleaseKernel( kUpdateH );
        if( prog )        aApi.ReleaseProgram( prog );
        if( queue )       aApi.ReleaseCommandQueue( queue );
        if( ctx )         aApi.ReleaseContext( ctx );
        *this = CACHED_CL_PIPELINE{};
    }
};


class CL_PIPELINE_CACHE
{
public:
    static CL_PIPELINE_CACHE& Get()
    {
        static CL_PIPELINE_CACHE instance;
        return instance;
    }

    ~CL_PIPELINE_CACHE()
    {
        const CL::API& api = CL::API::Get();
        if( !api.loaded )
            return;

        for( auto& [key, pipe] : m_cache )
            pipe.Release( api );
    }

    std::mutex& Mutex() { return m_mutex; }

    CACHED_CL_PIPELINE* AcquireLocked( const CL::API& aApi, const GPU_DEVICE_INFO& aTarget,
                                       std::string& aErrorOut )
    {
        auto key = std::make_pair( aTarget.platformIndex, aTarget.deviceIndex );
        auto it  = m_cache.find( key );
        if( it != m_cache.end() )
            return &it->second;

        CL::cl_uint numPlatforms = 0;
        aApi.GetPlatformIDs( 0, nullptr, &numPlatforms );
        if( aTarget.platformIndex < 0 || aTarget.platformIndex >= static_cast<int>( numPlatforms ) )
        {
            aErrorOut = "OpenCL platform index out of range.";
            return nullptr;
        }

        std::vector<CL::cl_platform_id> platforms( numPlatforms );
        aApi.GetPlatformIDs( numPlatforms, platforms.data(), nullptr );

        CL::cl_uint numDevs = 0;
        aApi.GetDeviceIDs( platforms[aTarget.platformIndex], CL::CL_DEVICE_TYPE_GPU, 0, nullptr, &numDevs );
        if( aTarget.deviceIndex < 0 || aTarget.deviceIndex >= static_cast<int>( numDevs ) )
        {
            aErrorOut = "OpenCL GPU device index out of range.";
            return nullptr;
        }

        std::vector<CL::cl_device_id> clDevs( numDevs );
        aApi.GetDeviceIDs( platforms[aTarget.platformIndex], CL::CL_DEVICE_TYPE_GPU, numDevs, clDevs.data(), nullptr );
        CL::cl_device_id clDev = clDevs[aTarget.deviceIndex];

        CACHED_CL_PIPELINE pipe;
        CL::cl_int         err = CL::CL_SUCCESS;

        pipe.ctx = aApi.CreateContext( nullptr, 1, &clDev, nullptr, nullptr, &err );
        if( !pipe.ctx || err != CL::CL_SUCCESS )
        {
            aErrorOut = "Failed to create OpenCL context on " + aTarget.deviceName
                        + " (error " + std::to_string( err ) + ").";
            return nullptr;
        }

        pipe.queue = aApi.CreateCommandQueue( pipe.ctx, clDev, 0, &err );
        if( !pipe.queue || err != CL::CL_SUCCESS )
        {
            pipe.Release( aApi );
            aErrorOut = "Failed to create OpenCL command queue (error " + std::to_string( err ) + ").";
            return nullptr;
        }

        const char* srcPtr = kOpenClFdtdKernelSource;
        size_t      srcLen = std::strlen( kOpenClFdtdKernelSource );
        pipe.prog = aApi.CreateProgramWithSource( pipe.ctx, 1, &srcPtr, &srcLen, &err );
        if( !pipe.prog || err != CL::CL_SUCCESS )
        {
            pipe.Release( aApi );
            aErrorOut = "Failed to create OpenCL program (error " + std::to_string( err ) + ").";
            return nullptr;
        }

        err = aApi.BuildProgram( pipe.prog, 1, &clDev, "-cl-mad-enable -cl-no-signed-zeros", nullptr, nullptr );
        if( err != CL::CL_SUCCESS )
        {
            size_t logSize = 0;
            aApi.GetProgramBuildInfo( pipe.prog, clDev, CL::CL_PROGRAM_BUILD_LOG, 0, nullptr, &logSize );
            std::string buildLog( logSize, '\0' );
            if( logSize > 0 )
                aApi.GetProgramBuildInfo( pipe.prog, clDev, CL::CL_PROGRAM_BUILD_LOG, logSize, buildLog.data(), nullptr );

            pipe.Release( aApi );
            aErrorOut = "OpenCL FDTD kernel compilation failed: " + buildLog;
            return nullptr;
        }

        pipe.kUpdateH    = aApi.CreateKernel( pipe.prog, "fdtd_update_h", &err );
        pipe.kMurSave    = aApi.CreateKernel( pipe.prog, "fdtd_mur_save", &err );
        pipe.kUpdateE    = aApi.CreateKernel( pipe.prog, "fdtd_update_e", &err );
        pipe.kMurApply   = aApi.CreateKernel( pipe.prog, "fdtd_mur_apply", &err );
        pipe.kPorts      = aApi.CreateKernel( pipe.prog, "fdtd_apply_ports_and_probe", &err );
        pipe.kFieldSlice = aApi.CreateKernel( pipe.prog, "fdtd_accumulate_field_slice", &err );
        pipe.kReduceEng  = aApi.CreateKernel( pipe.prog, "fdtd_reduce_energy", &err );

        if( !pipe.kUpdateH || !pipe.kMurSave || !pipe.kUpdateE || !pipe.kMurApply
            || !pipe.kPorts || !pipe.kFieldSlice || !pipe.kReduceEng )
        {
            pipe.Release( aApi );
            aErrorOut = "Failed to create one or more OpenCL FDTD kernels.";
            return nullptr;
        }

        auto [insIt, _] = m_cache.emplace( key, pipe );
        return &insIt->second;
    }

private:
    std::mutex                                         m_mutex;
    std::map<std::pair<int, int>, CACHED_CL_PIPELINE>  m_cache;
};


struct ScopedClMem
{
    const CL::API* api = nullptr;
    CL::cl_mem     mem = nullptr;

    ScopedClMem() = default;
    ScopedClMem( const CL::API* aApi, CL::cl_mem aMem ) : api( aApi ), mem( aMem ) {}
    ~ScopedClMem()
    {
        if( mem && api )
            api->ReleaseMemObject( mem );
    }

    ScopedClMem( const ScopedClMem& )            = delete;
    ScopedClMem& operator=( const ScopedClMem& ) = delete;
};


static size_t RoundUp( size_t aValue, size_t aMultiple )
{
    return ( ( aValue + aMultiple - 1 ) / aMultiple ) * aMultiple;
}


bool RunGpuFdtdSimulation( int aGpuDeviceIndex, const GPU_FDTD_INPUT& aInput,
                           GPU_FDTD_OUTPUT& aOutput, std::atomic<bool>* aCancelFlag,
                           const GPU_PROGRESS_CB& aProgressCb, std::string& aErrorOut )
{
    const CL::API& api = CL::API::Get();

    if( !api.loaded )
    {
        aErrorOut = "OpenCL runtime library (libOpenCL) is not available on this system.";
        return false;
    }

    std::vector<GPU_DEVICE_INFO> devices = EnumerateGpuDevices();

    if( devices.empty() )
    {
        aErrorOut = "No OpenCL GPU compute devices were detected.";
        return false;
    }

    if( aGpuDeviceIndex < 0 || aGpuDeviceIndex >= static_cast<int>( devices.size() ) )
    {
        aErrorOut = "Requested OpenCL GPU device index " + std::to_string( aGpuDeviceIndex )
                    + " is unavailable (detected " + std::to_string( devices.size() ) + " GPU device(s)).";
        return false;
    }

    const GPU_DEVICE_INFO& target = devices[aGpuDeviceIndex];

    // Serialize access to cached per-device command queue & compiled kernels
    CL_PIPELINE_CACHE&           cache = CL_PIPELINE_CACHE::Get();
    std::lock_guard<std::mutex>  lock( cache.Mutex() );
    CACHED_CL_PIPELINE*          pipe  = cache.AcquireLocked( api, target, aErrorOut );

    if( !pipe )
        return false;

    CL::cl_context       ctx   = pipe->ctx;
    CL::cl_command_queue queue = pipe->queue;
    CL::cl_int           err   = CL::CL_SUCCESS;

    const int    nx         = aInput.nx;
    const int    ny         = aInput.ny;
    const int    nz         = aInput.nz;
    const size_t totalCells = static_cast<size_t>( nx ) * ny * nz;
    const size_t fieldBytes = totalCells * sizeof( float );
    const int    nPorts     = static_cast<int>( aInput.ports->size() );
    const bool   useMur     = ( aInput.boundaryType == static_cast<int>( BOUNDARY_TYPE::MUR )
                                || aInput.boundaryType == static_cast<int>( BOUNDARY_TYPE::PML_8 ) );

    bool initFailed = false;

    auto makeZeroBuf = [&]( size_t aBytes ) -> CL::cl_mem
    {
        const size_t sz = std::max<size_t>( aBytes, sizeof( float ) );

#ifdef __APPLE__
        // Apple OpenCL can report a successful fill but start with nonzero fields.
        // Copy the initial state at creation, just as for the coefficient buffers.
        std::vector<float> zeros( sz / sizeof( float ), 0.0f );
        CL::cl_mem m = api.CreateBuffer( ctx, CL::CL_MEM_READ_WRITE | CL::CL_MEM_COPY_HOST_PTR,
                                         sz, zeros.data(), &err );
#else
        CL::cl_mem m = api.CreateBuffer( ctx, CL::CL_MEM_READ_WRITE, sz, nullptr, &err );

        if( m && err == CL::CL_SUCCESS )
        {
            const float zero = 0.0f;
            err = api.EnqueueFillBuffer( queue, m, &zero, sizeof( zero ), 0, sz, 0, nullptr, nullptr );
        }
#endif

        if( !m || err != CL::CL_SUCCESS )
            initFailed = true;

        return m;
    };

    auto makeRoBuf = [&]( const void* aData, size_t aBytes ) -> CL::cl_mem
    {
        CL::cl_mem m = api.CreateBuffer( ctx, CL::CL_MEM_READ_ONLY | CL::CL_MEM_COPY_HOST_PTR,
                                         aBytes, const_cast<void*>( aData ), &err );

        if( !m || err != CL::CL_SUCCESS )
            initFailed = true;

        return m;
    };

    ScopedClMem dEx( &api, makeZeroBuf( fieldBytes ) );
    ScopedClMem dEy( &api, makeZeroBuf( fieldBytes ) );
    ScopedClMem dEz( &api, makeZeroBuf( fieldBytes ) );
    ScopedClMem dHx( &api, makeZeroBuf( fieldBytes ) );
    ScopedClMem dHy( &api, makeZeroBuf( fieldBytes ) );
    ScopedClMem dHz( &api, makeZeroBuf( fieldBytes ) );

    ScopedClMem dCaX( &api, makeRoBuf( aInput.caX->data(), fieldBytes ) );
    ScopedClMem dCbX( &api, makeRoBuf( aInput.cbX->data(), fieldBytes ) );
    ScopedClMem dCaY( &api, makeRoBuf( aInput.caY->data(), fieldBytes ) );
    ScopedClMem dCbY( &api, makeRoBuf( aInput.cbY->data(), fieldBytes ) );
    ScopedClMem dCaZ( &api, makeRoBuf( aInput.caZ->data(), fieldBytes ) );
    ScopedClMem dCbZ( &api, makeRoBuf( aInput.cbZ->data(), fieldBytes ) );

    ScopedClMem dDaX( &api, makeRoBuf( aInput.daX->data(), fieldBytes ) );
    ScopedClMem dDbX( &api, makeRoBuf( aInput.dbX->data(), fieldBytes ) );
    ScopedClMem dDaY( &api, makeRoBuf( aInput.daY->data(), fieldBytes ) );
    ScopedClMem dDbY( &api, makeRoBuf( aInput.dbY->data(), fieldBytes ) );
    ScopedClMem dDaZ( &api, makeRoBuf( aInput.daZ->data(), fieldBytes ) );
    ScopedClMem dDbZ( &api, makeRoBuf( aInput.dbZ->data(), fieldBytes ) );

    ScopedClMem dInvDx( &api, makeRoBuf( aInput.invDx->data(), aInput.invDx->size() * sizeof( float ) ) );
    ScopedClMem dInvDy( &api, makeRoBuf( aInput.invDy->data(), aInput.invDy->size() * sizeof( float ) ) );
    ScopedClMem dInvDz( &api, makeRoBuf( aInput.invDz->data(), aInput.invDz->size() * sizeof( float ) ) );
    ScopedClMem dInvDxD( &api, makeRoBuf( aInput.invDxDual->data(), aInput.invDxDual->size() * sizeof( float ) ) );
    ScopedClMem dInvDyD( &api, makeRoBuf( aInput.invDyDual->data(), aInput.invDyDual->size() * sizeof( float ) ) );
    ScopedClMem dInvDzD( &api, makeRoBuf( aInput.invDzDual->data(), aInput.invDzDual->size() * sizeof( float ) ) );
    ScopedClMem dDz( &api, makeRoBuf( aInput.dz->data(), aInput.dz->size() * sizeof( float ) ) );

    // 1st-order Mur boundary face buffers
    size_t yzBytes = static_cast<size_t>( ny ) * nz * sizeof( float );
    size_t xzBytes = static_cast<size_t>( nx ) * nz * sizeof( float );
    size_t xyBytes = static_cast<size_t>( nx ) * ny * sizeof( float );

    ScopedClMem dMurX0Ey( &api, makeZeroBuf( useMur ? yzBytes : 4 ) );
    ScopedClMem dMurX0Ez( &api, makeZeroBuf( useMur ? yzBytes : 4 ) );
    ScopedClMem dMurX1Ey( &api, makeZeroBuf( useMur ? yzBytes : 4 ) );
    ScopedClMem dMurX1Ez( &api, makeZeroBuf( useMur ? yzBytes : 4 ) );
    ScopedClMem dMurY0Ex( &api, makeZeroBuf( useMur ? xzBytes : 4 ) );
    ScopedClMem dMurY0Ez( &api, makeZeroBuf( useMur ? xzBytes : 4 ) );
    ScopedClMem dMurY1Ex( &api, makeZeroBuf( useMur ? xzBytes : 4 ) );
    ScopedClMem dMurY1Ez( &api, makeZeroBuf( useMur ? xzBytes : 4 ) );
    ScopedClMem dMurZ0Ex( &api, makeZeroBuf( useMur ? xyBytes : 4 ) );
    ScopedClMem dMurZ0Ey( &api, makeZeroBuf( useMur ? xyBytes : 4 ) );
    ScopedClMem dMurZ1Ex( &api, makeZeroBuf( useMur ? xyBytes : 4 ) );
    ScopedClMem dMurZ1Ey( &api, makeZeroBuf( useMur ? xyBytes : 4 ) );

    size_t        portDescBytes = std::max<size_t>( 1, aInput.ports->size() ) * sizeof( GPU_PORT_DESC );
    GPU_PORT_DESC dummyPort{};
    ScopedClMem   dPorts( &api, makeRoBuf( aInput.ports->empty() ? &dummyPort : aInput.ports->data(),
                                           portDescBytes ) );

    size_t portSamplesBytes =
            std::max<size_t>( 1, static_cast<size_t>( aInput.maxSteps ) * std::max( 1, nPorts ) )
            * sizeof( float );
    ScopedClMem dPortV( &api, makeZeroBuf( portSamplesBytes ) );
    ScopedClMem dPortI( &api, makeZeroBuf( portSamplesBytes ) );

    ScopedClMem dFieldSlice( &api, makeZeroBuf( xyBytes ) );

    const size_t reduceGroups = 64;
    const size_t reduceLocal  = 256;
    const size_t reduceGlobal = reduceGroups * reduceLocal;
    ScopedClMem  dPartials( &api, makeZeroBuf( reduceGroups * sizeof( float ) ) );

    if( initFailed )
    {
        aErrorOut = "Failed to initialize OpenCL buffers on " + target.deviceName + ".";
        return false;
    }

    // Bind static kernel arguments
    int arg = 0;
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( int ), &nx );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( int ), &ny );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( int ), &nz );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dEx.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dEy.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dEz.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dHx.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dHy.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dHz.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDaX.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDbX.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDaY.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDbY.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDaZ.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dDbZ.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dInvDx.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dInvDy.mem );
    api.SetKernelArg( pipe->kUpdateH, arg++, sizeof( CL::cl_mem ), &dInvDz.mem );

    if( useMur )
    {
        arg = 0;
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( int ), &nx );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( int ), &ny );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( int ), &nz );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dEx.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dEy.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dEz.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurX0Ey.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurX0Ez.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurX1Ey.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurX1Ez.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurY0Ex.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurY0Ez.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurY1Ex.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurY1Ez.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurZ0Ex.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurZ0Ey.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurZ1Ex.mem );
        api.SetKernelArg( pipe->kMurSave, arg++, sizeof( CL::cl_mem ), &dMurZ1Ey.mem );

        arg = 0;
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( int ), &nx );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( int ), &ny );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( int ), &nz );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffX0 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffX1 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffY0 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffY1 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffZ0 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( float ), &aInput.murCoeffZ1 );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dEx.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dEy.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dEz.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurX0Ey.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurX0Ez.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurX1Ey.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurX1Ez.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurY0Ex.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurY0Ez.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurY1Ex.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurY1Ez.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurZ0Ex.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurZ0Ey.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurZ1Ex.mem );
        api.SetKernelArg( pipe->kMurApply, arg++, sizeof( CL::cl_mem ), &dMurZ1Ey.mem );
    }

    arg = 0;
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( int ), &nx );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( int ), &ny );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( int ), &nz );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dEx.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dEy.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dEz.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dHx.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dHy.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dHz.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCaX.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCbX.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCaY.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCbY.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCaZ.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dCbZ.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dInvDxD.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dInvDyD.mem );
    api.SetKernelArg( pipe->kUpdateE, arg++, sizeof( CL::cl_mem ), &dInvDzD.mem );

    arg = 0;
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( int ), &nx );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( int ), &ny );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( int ), &nz );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( int ), &nPorts );
    arg += 2; // step (4) and vSrc (5) set per step
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dEz.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dCbZ.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dHx.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dHy.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dInvDxD.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dInvDyD.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dDz.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dPorts.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dPortV.mem );
    api.SetKernelArg( pipe->kPorts, arg++, sizeof( CL::cl_mem ), &dPortI.mem );

    int kSlice = std::clamp( aInput.fieldSliceK, 0, nz - 1 );
    api.SetKernelArg( pipe->kFieldSlice, 0, sizeof( int ), &nx );
    api.SetKernelArg( pipe->kFieldSlice, 1, sizeof( int ), &ny );
    api.SetKernelArg( pipe->kFieldSlice, 2, sizeof( int ), &kSlice );
    api.SetKernelArg( pipe->kFieldSlice, 3, sizeof( CL::cl_mem ), &dEx.mem );
    api.SetKernelArg( pipe->kFieldSlice, 4, sizeof( CL::cl_mem ), &dEy.mem );
    api.SetKernelArg( pipe->kFieldSlice, 5, sizeof( CL::cl_mem ), &dEz.mem );
    api.SetKernelArg( pipe->kFieldSlice, 6, sizeof( CL::cl_mem ), &dFieldSlice.mem );

    int totalCellsInt = static_cast<int>( totalCells );
    api.SetKernelArg( pipe->kReduceEng, 0, sizeof( int ), &totalCellsInt );
    api.SetKernelArg( pipe->kReduceEng, 1, sizeof( CL::cl_mem ), &dEx.mem );
    api.SetKernelArg( pipe->kReduceEng, 2, sizeof( CL::cl_mem ), &dEy.mem );
    api.SetKernelArg( pipe->kReduceEng, 3, sizeof( CL::cl_mem ), &dEz.mem );
    api.SetKernelArg( pipe->kReduceEng, 4, sizeof( CL::cl_mem ), &dPartials.mem );
    api.SetKernelArg( pipe->kReduceEng, 5, reduceLocal * sizeof( float ), nullptr );

    const size_t local3D[3]  = { 16, 8, 2 };
    const size_t global3D[3] = {
        RoundUp( static_cast<size_t>( nx ), local3D[0] ),
        RoundUp( static_cast<size_t>( ny ), local3D[1] ),
        RoundUp( static_cast<size_t>( nz ), local3D[2] )
    };
    const size_t globalPorts = static_cast<size_t>( std::max( 1, nPorts ) );
    const size_t local2D[2]  = { 16, 16 };
    const size_t global2D[2] = {
        RoundUp( static_cast<size_t>( nx ), local2D[0] ),
        RoundUp( static_cast<size_t>( ny ), local2D[1] )
    };
    const size_t maxFaceU    = static_cast<size_t>( std::max( nx, ny ) );
    const size_t maxFaceV    = static_cast<size_t>( std::max( ny, nz ) );
    const size_t globalMur[2] = {
        RoundUp( maxFaceU, local2D[0] ),
        RoundUp( maxFaceV, local2D[1] )
    };

    api.Finish( queue );
    auto tStart = std::chrono::steady_clock::now();

    const int          chunkSteps = 200;
    double             peakEnergy = 0.0;
    int                executed   = 0;
    std::vector<float> partials( reduceGroups, 0.0f );

    aOutput.energySteps.clear();
    aOutput.energyDb.clear();

    for( int step = 0; step < aInput.maxSteps; ++step )
    {
        if( aCancelFlag && aCancelFlag->load( std::memory_order_relaxed ) )
        {
            aErrorOut = "Simulation cancelled by user.";
            return false;
        }

        CL::cl_int rc = api.EnqueueNDRangeKernel( queue, pipe->kUpdateH, 3, nullptr, global3D, local3D, 0, nullptr, nullptr );

        if( useMur )
            rc |= api.EnqueueNDRangeKernel( queue, pipe->kMurSave, 2, nullptr, globalMur, local2D, 0, nullptr, nullptr );

        rc |= api.EnqueueNDRangeKernel( queue, pipe->kUpdateE, 3, nullptr, global3D, local3D, 0, nullptr, nullptr );

        if( useMur )
            rc |= api.EnqueueNDRangeKernel( queue, pipe->kMurApply, 2, nullptr, globalMur, local2D, 0, nullptr, nullptr );

        if( nPorts > 0 )
        {
            float vSrc = ( step < static_cast<int>( aInput.sourceWave->size() ) )
                                 ? ( *aInput.sourceWave )[step]
                                 : 0.0f;
            api.SetKernelArg( pipe->kPorts, 4, sizeof( int ), &step );
            api.SetKernelArg( pipe->kPorts, 5, sizeof( float ), &vSrc );
            rc |= api.EnqueueNDRangeKernel( queue, pipe->kPorts, 1, nullptr, &globalPorts, nullptr, 0, nullptr, nullptr );
        }

        if( aInput.recordFieldMap && ( step % 8 == 0 ) )
        {
            rc |= api.EnqueueNDRangeKernel( queue, pipe->kFieldSlice, 2, nullptr, global2D, local2D, 0, nullptr, nullptr );
        }

        if( rc != CL::CL_SUCCESS )
        {
            aErrorOut = "OpenCL kernel enqueue failed during timestep " + std::to_string( step )
                        + " (error " + std::to_string( rc ) + ").";
            return false;
        }

        executed = step + 1;

        if( executed % chunkSteps == 0 || executed == aInput.maxSteps )
        {
            api.EnqueueNDRangeKernel( queue, pipe->kReduceEng, 1, nullptr, &reduceGlobal, &reduceLocal, 0, nullptr, nullptr );
            api.EnqueueReadBuffer( queue, dPartials.mem, CL::CL_TRUE, 0,
                                   reduceGroups * sizeof( float ), partials.data(), 0, nullptr, nullptr );

            double energy = 0.0;
            for( float v : partials )
                energy += static_cast<double>( v );

            if( !std::isfinite( energy ) )
            {
                aErrorOut = "Non-finite OpenCL field energy at timestep " + std::to_string( executed );
                return false;
            }

            if( energy > peakEnergy )
                peakEnergy = energy;

            double energyDb = ( peakEnergy > 1e-30 && energy > 1e-30 )
                                      ? 10.0 * std::log10( energy / peakEnergy )
                                      : 0.0;

            aOutput.energySteps.push_back( executed );
            aOutput.energyDb.push_back( static_cast<float>( energyDb ) );

            double elapsedSec = std::chrono::duration<double>( std::chrono::steady_clock::now() - tStart ).count();
            double mSamples   = ( elapsedSec > 1e-9 )
                                        ? ( static_cast<double>( totalCells ) * executed ) / ( elapsedSec * 1e6 )
                                        : 0.0;

            if( aProgressCb )
                aProgressCb( executed, aInput.maxSteps, energyDb, mSamples );

            if( executed >= std::min( 600, aInput.maxSteps / 2 ) && peakEnergy > 1e-20
                && energyDb <= aInput.endCriteriaDb )
            {
                break;
            }
        }
    }

    api.Finish( queue );
    double elapsedMs = std::chrono::duration<double, std::milli>(
                               std::chrono::steady_clock::now() - tStart )
                               .count();

    aOutput.stepsExecuted  = executed;
    aOutput.elapsedMs      = elapsedMs;
    aOutput.mSamplesPerSec = ( elapsedMs > 1e-6 )
                                     ? ( static_cast<double>( totalCells ) * executed ) / ( elapsedMs * 1e3 )
                                     : 0.0;
    aOutput.deviceName     = target.deviceName;
    aOutput.platformName   = target.platformName;
    aOutput.vramBytes      = target.vramBytes;
    aOutput.computeUnits   = target.computeUnits;

    if( nPorts > 0 )
    {
        size_t count = static_cast<size_t>( executed ) * nPorts;
        aOutput.portVoltage.resize( count, 0.0f );
        aOutput.portCurrent.resize( count, 0.0f );
        api.EnqueueReadBuffer( queue, dPortV.mem, CL::CL_TRUE, 0, count * sizeof( float ),
                               aOutput.portVoltage.data(), 0, nullptr, nullptr );
        api.EnqueueReadBuffer( queue, dPortI.mem, CL::CL_TRUE, 0, count * sizeof( float ),
                               aOutput.portCurrent.data(), 0, nullptr, nullptr );
    }

    if( aInput.recordFieldMap )
    {
        aOutput.fieldSliceXY.resize( static_cast<size_t>( nx ) * ny, 0.0f );
        api.EnqueueReadBuffer( queue, dFieldSlice.mem, CL::CL_TRUE, 0, xyBytes,
                               aOutput.fieldSliceXY.data(), 0, nullptr, nullptr );
    }

    return true;
}

} // namespace OPENEMS
