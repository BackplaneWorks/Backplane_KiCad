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

#include "command.h"
#include <jobs/job_multiboard.h>

namespace CLI
{
struct MULTIBOARD_COMMAND : public COMMAND
{
    MULTIBOARD_COMMAND() : COMMAND( "multiboard" )
    {
        m_argParser.add_description( UTF8STDSTR( _( "Multi-board system schematic (.kicad_mbsch) "
                                                    "and 3D assembly (.kicad_mbasm)" ) ) );
    }
};


/// One subcommand per JOB_MULTIBOARD action.
class MULTIBOARD_ACTION_COMMAND : public COMMAND
{
public:
    MULTIBOARD_ACTION_COMMAND( const std::string& aName, const std::string& aDescription,
                               JOB_MULTIBOARD::ACTION aAction );

protected:
    int doPerform( KIWAY& aKiway ) override;

private:
    JOB_MULTIBOARD::ACTION m_action;
};
} // namespace CLI
