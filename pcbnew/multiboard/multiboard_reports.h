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

#ifndef MULTIBOARD_REPORTS_H
#define MULTIBOARD_REPORTS_H

#include "multiboard_assembly.h"

class JOB_MULTIBOARD;
class REPORTER;

/// System netlist as a KiCad-style S-expression (multiboard_netlist ...).
std::string MbFormatNetlist( const MB_SYSTEM& aSystem );

/// Connection BOM: one line per board entry used by a connection and per cable/harness.
std::string MbFormatBomCsv( const MB_SYSTEM& aSystem );

/// Pin-level connection table (Connection Manager contents) as CSV.
std::string MbFormatConnectionsCsv( const MB_SYSTEM& aSystem );

std::string MbFormatErcReport( const MB_SYSTEM& aSystem, const std::vector<MB_ERC_ITEM>& aItems,
                               const std::vector<MB_INTERFERENCE>* aInterference );
std::string MbFormatErcJson( const MB_SYSTEM& aSystem, const std::vector<MB_ERC_ITEM>& aItems,
                             const std::vector<MB_INTERFERENCE>* aInterference );

std::string MbInterferenceText( const MB_INTERFERENCE& aHit );

/// Run a `kicad-cli multiboard` job.  Returns a CLI exit code.
int MbRunJob( JOB_MULTIBOARD& aJob, REPORTER& aReporter );

#endif // MULTIBOARD_REPORTS_H
