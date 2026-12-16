/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#pragma once

#include "openems_settings.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace OPENEMS
{

struct GPU_DEVICE_INFO
{
    int         platformIndex    = -1;
    int         deviceIndex      = -1;
    std::string platformName;
    std::string deviceName;
    std::string vendorName;
    std::string driverVersion;
    uint64_t    vramBytes        = 0;
    uint32_t    computeUnits     = 0;
    uint64_t    maxWorkGroupSize = 0;

    std::string FormatDisplayLabel() const;
};

struct GPU_PORT_DESC
{
    int   i0             = 0;
    int   i1             = 0;
    int   j0             = 0;
    int   j1             = 0;
    int   k0             = 0;
    int   k1             = 0;
    int   kMid           = 0;
    int   active         = 0;
    float impedanceOhm   = 50.0f;
    float areaM2         = 1e-6f;
    float heightM        = 1e-3f;
    float invCellCountXY = 1.0f;
};

struct GPU_FDTD_INPUT
{
    int   nx             = 0;
    int   ny             = 0;
    int   nz             = 0;
    int   maxSteps       = 0;
    int   boundaryType   = 0; // BOUNDARY_TYPE
    int   fieldSliceK    = 0;
    bool  recordFieldMap = true;
    float dt             = 0.0f;
    float endCriteriaDb  = -40.0f;
    float murCoeffX0     = 0.0f;
    float murCoeffX1     = 0.0f;
    float murCoeffY0     = 0.0f;
    float murCoeffY1     = 0.0f;
    float murCoeffZ0     = 0.0f;
    float murCoeffZ1     = 0.0f;

    // Non-uniform mesh spacings (meters)
    const std::vector<float>* invDx     = nullptr;
    const std::vector<float>* invDy     = nullptr;
    const std::vector<float>* invDz     = nullptr;
    const std::vector<float>* invDxDual = nullptr;
    const std::vector<float>* invDyDual = nullptr;
    const std::vector<float>* invDzDual = nullptr;
    const std::vector<float>* dx        = nullptr;
    const std::vector<float>* dy        = nullptr;
    const std::vector<float>* dz        = nullptr;

    // Per-cell FDTD update coefficients (size nx * ny * nz)
    const std::vector<float>* caX = nullptr;
    const std::vector<float>* cbX = nullptr;
    const std::vector<float>* caY = nullptr;
    const std::vector<float>* cbY = nullptr;
    const std::vector<float>* caZ = nullptr;
    const std::vector<float>* cbZ = nullptr;

    const std::vector<float>* daX = nullptr;
    const std::vector<float>* dbX = nullptr;
    const std::vector<float>* daY = nullptr;
    const std::vector<float>* dbY = nullptr;
    const std::vector<float>* daZ = nullptr;
    const std::vector<float>* dbZ = nullptr;

    // Ports & precomputed source excitation waveform V_src(step)
    const std::vector<GPU_PORT_DESC>* ports      = nullptr;
    const std::vector<float>*         sourceWave = nullptr; // size maxSteps
};

struct GPU_FDTD_OUTPUT
{
    int                stepsExecuted = 0;
    double             elapsedMs     = 0.0;
    double             mSamplesPerSec = 0.0;
    std::string        deviceName;
    std::string        platformName;
    uint64_t           vramBytes     = 0;
    uint32_t           computeUnits  = 0;

    // Flattened [step * nPorts + p]
    std::vector<float> portVoltage;
    std::vector<float> portCurrent;

    // Recorded every chunk for convergence plotting
    std::vector<int>   energySteps;
    std::vector<float> energyDb;

    // 2D |E(x,y)| peak magnitude map at fieldSliceK (size nx * ny)
    std::vector<float> fieldSliceXY;
};

using GPU_PROGRESS_CB = std::function<void( int aStep, int aMaxSteps, double aEnergyDb,
                                            double aMSamplesPerSec )>;

/**
 * Enumerate available OpenCL GPU compute devices via runtime dynamic loading.
 * Safe to call even when no OpenCL ICD or GPU is present on the host.
 */
std::vector<GPU_DEVICE_INFO> EnumerateGpuDevices();

/**
 * Execute the 3D non-uniform rectilinear Yee FDTD simulation on the selected OpenCL GPU.
 * Returns true on genuine GPU execution; false (with aErrorOut populated) on failure or cancel.
 */
bool RunGpuFdtdSimulation( int aGpuDeviceIndex, const GPU_FDTD_INPUT& aInput,
                           GPU_FDTD_OUTPUT& aOutput, std::atomic<bool>* aCancelFlag,
                           const GPU_PROGRESS_CB& aProgressCb, std::string& aErrorOut );

} // namespace OPENEMS
