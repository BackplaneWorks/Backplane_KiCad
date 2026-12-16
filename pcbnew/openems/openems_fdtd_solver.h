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

#include "openems_board_extractor.h"
#include "openems_settings.h"

#include <atomic>
#include <complex>
#include <functional>
#include <string>
#include <vector>

namespace OPENEMS
{

struct SIMULATION_RESULT
{
    bool            success            = false;
    std::string     errorMessage;

    COMPUTE_BACKEND requestedBackend   = COMPUTE_BACKEND::GPU_OPENCL;
    COMPUTE_BACKEND executedBackend    = COMPUTE_BACKEND::GPU_OPENCL;
    bool            usedFallback       = false;
    std::string     executedDeviceName;
    int             threadsUsed        = 1;

    int             nx                 = 0;
    int             ny                 = 0;
    int             nz                 = 0;
    size_t          totalCells         = 0;
    int             stepsExecuted      = 0;
    double          dtSec              = 0.0;
    double          elapsedMs          = 0.0;
    double          mSamplesPerSec     = 0.0;
    double          finalEnergyDb      = 0.0;

    // Frequency-domain S-parameters & input impedance
    int                                          numPorts = 0;
    double                                       z0Ohm    = 50.0;
    std::vector<double>                          freqsGHz;
    // sMatrix[fIdx][i * numPorts + j] = S_{ij}
    std::vector<std::vector<std::complex<double>>> sMatrix;
    std::vector<std::complex<double>>            zInPort1Ohm;

    // Convenience curves for direct plotting
    std::vector<double>                          s11Db;
    std::vector<double>                          s11Deg;
    std::vector<double>                          s21Db;
    std::vector<double>                          s21Deg;
    std::vector<double>                          s12Db;
    std::vector<double>                          s12Deg;
    std::vector<double>                          s22Db;
    std::vector<double>                          s22Deg;
    std::vector<double>                          z11MagOhm;
    std::vector<double>                          z11RealOhm;
    std::vector<double>                          z11ImagOhm;
    double                                       reciprocityMaxErr = 0.0;

    // Time-domain port waveforms (ns, Volts, Amps)
    std::vector<double>                          timeNs;
    std::vector<std::vector<double>>             portVoltageV;  // [port][step]
    std::vector<std::vector<double>>             portCurrentA;  // [port][step]
    std::vector<double>                          sourceVoltageV;

    // Energy convergence curve
    std::vector<int>                             energySteps;
    std::vector<double>                          energyDb;

    // 2D E-field magnitude slice at signal copper layer (nx * ny)
    std::vector<float>                           fieldSliceXY;
    double                                       fieldSliceZMm = 0.0;

    // Generated CSXCAD XML text
    std::string                                  csxCadXml;
    std::vector<std::string>                     logLines;
};

using LOG_CALLBACK      = std::function<void( const std::string& aLine )>;
using PROGRESS_CALLBACK = std::function<void( int aStep, int aMaxSteps, double aEnergyDb,
                                              double aMSamplesPerSec )>;

/**
 * Run a real 3D FDTD electromagnetic simulation of the extracted PCB model using the
 * selected compute backend (CPU Single-thread, CPU Multi-thread, GPU OpenCL, or External openEMS).
 */
SIMULATION_RESULT RunFdtdSimulation( const BOARD_EM_MODEL& aModel,
                                     const GLOBAL_SETTINGS& aSettings,
                                     std::atomic<bool>* aCancelFlag = nullptr,
                                     const LOG_CALLBACK& aLogCb = {},
                                     const PROGRESS_CALLBACK& aProgressCb = {} );

} // namespace OPENEMS
