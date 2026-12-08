/*
 * This program source code file is part of Backplane KiCad, a free EDA CAD application.
 *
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

#ifndef KICAD_CLI_COMMAND_MULTIBOARD_H
#define KICAD_CLI_COMMAND_MULTIBOARD_H

#include "command.h"

namespace CLI
{

class MULTIBOARD_COMMAND : public COMMAND
{
public:
    MULTIBOARD_COMMAND() : COMMAND( "multiboard" )
    {
        m_argParser.add_description(
                "Altium-style Multi-Board schematic ERC, ECO, netlist/BOM, and 3D STEP assembly tools" );
    }
};

class MULTIBOARD_ERC_COMMAND : public COMMAND
{
public:
    MULTIBOARD_ERC_COMMAND();

protected:
    int doPerform( KIWAY& aKiway ) override;
};

class MULTIBOARD_NETLIST_COMMAND : public COMMAND
{
public:
    MULTIBOARD_NETLIST_COMMAND();

protected:
    int doPerform( KIWAY& aKiway ) override;
};

class MULTIBOARD_BOM_COMMAND : public COMMAND
{
public:
    MULTIBOARD_BOM_COMMAND();

protected:
    int doPerform( KIWAY& aKiway ) override;
};

class MULTIBOARD_ECO_COMMAND : public COMMAND
{
public:
    MULTIBOARD_ECO_COMMAND();

protected:
    int doPerform( KIWAY& aKiway ) override;
};

class MULTIBOARD_STEP_COMMAND : public COMMAND
{
public:
    MULTIBOARD_STEP_COMMAND();

protected:
    int doPerform( KIWAY& aKiway ) override;
};

} // namespace CLI

#endif // KICAD_CLI_COMMAND_MULTIBOARD_H
