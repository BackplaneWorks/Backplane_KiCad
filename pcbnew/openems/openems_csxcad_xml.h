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

#include <complex>
#include <string>
#include <vector>

namespace OPENEMS
{

/**
 * Generate a valid openEMS CSXCAD XML document from an extracted KiCad board model
 * and solver settings.
 */
std::string GenerateCsxCadXml( const BOARD_EM_MODEL& aModel, const GLOBAL_SETTINGS& aSettings );

/**
 * Write openEMS CSXCAD XML to disk.
 */
bool WriteCsxCadXmlFile( const std::string& aFilePath, const BOARD_EM_MODEL& aModel,
                         const GLOBAL_SETTINGS& aSettings, std::string* aErrorOut = nullptr );

/**
 * Export complex S-parameters to standard Touchstone 1.0 format (.s1p, .s2p, ...).
 *
 * @param aFilePath   Destination path.
 * @param aFreqsGHz   Frequency vector in GHz.
 * @param aSMatrix    Flattened S-matrix per frequency: aSMatrix[fIdx][i * nPorts + j] = S_{ij}.
 * @param aNumPorts   Number of ports N.
 * @param aZ0Ohm      Reference impedance in Ohms (typically 50.0).
 * @param aDbAngle    If true writes DB (dB / deg); if false writes RI (Real / Imag).
 */
bool WriteTouchstoneFile( const std::string& aFilePath, const std::vector<double>& aFreqsGHz,
                          const std::vector<std::vector<std::complex<double>>>& aSMatrix,
                          int aNumPorts, double aZ0Ohm = 50.0, bool aDbAngle = true,
                          std::string* aErrorOut = nullptr );

} // namespace OPENEMS
