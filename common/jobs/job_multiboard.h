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

#pragma once

#include <jobs/job.h>

/// `kicad-cli multiboard ...`: one job type, dispatched to the PCB kiface by action.
class JOB_MULTIBOARD : public JOB
{
public:
    enum class ACTION
    {
        ERC,          ///< Cross-board ERC on a .kicad_mbsch (and 3D interference for a .kicad_mbasm)
        NETLIST,      ///< System netlist
        BOM,          ///< Connection / connector / cable BOM (CSV)
        ECO,          ///< Preview (and with apply, run) Import Changes or Update Child Boards
        STEP,         ///< Unified STEP of the mated assembly
        RENDER        ///< PNG render of the mated assembly
    };

    JOB_MULTIBOARD() : JOB( "multiboard", false ) {}

    ACTION   action = ACTION::ERC;
    wxString filename;
    wxString output;
    wxString format = wxT( "report" );   ///< ERC: report or json
    bool     ecoUpdateChildren = false;  ///< ECO: false = import changes, true = update children
    bool     apply = false;              ///< ECO: write the changes
    bool     exitCodeViolations = false;
    int      width = 1600;
    int      height = 1000;
    double   yaw = -50.0;
    double   pitch = 28.0;
};
