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
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <boost/test/unit_test.hpp>
#include <tool/tool_action.h>
#include <tool/tool_event.h>
#include <tool/tool_interactive.h>
#include <tool/tool_manager.h>

/**
 * Tests for TOOL_MANAGER::IsToolActive() during AF_NOTIFY (TC_MESSAGE) transitions.
 *
 * Global notification actions such as layer switches (PCB_ACTIONS::layerToggle, layerTop, ...)
 * are delivered to every tool that registered a Go() transition for them, even when that tool is
 * not active on the tool stack (for example, ROUTER_TOOL::onLayerCommand while selection is the
 * active tool). IsToolActive() must reflect whether the tool is actually activated on the active
 * tool stack, not merely that a transition handler is currently executing on it.
 */

namespace
{
const TOOL_ACTION ACT_START_TOOL( TOOL_ACTION_ARGS()
                                          .Name( "test.activeState.start" )
                                          .Scope( AS_GLOBAL ) );

const TOOL_ACTION ACT_NOTIFY_GLOBAL( TOOL_ACTION_ARGS()
                                             .Name( "test.activeState.notify" )
                                             .Scope( AS_GLOBAL )
                                             .Flags( AF_NOTIFY ) );


class ACTIVE_STATE_TOOL : public TOOL_INTERACTIVE
{
public:
    ACTIVE_STATE_TOOL() :
            TOOL_INTERACTIVE( "test.activeState" )
    {
    }

    void Reset( RESET_REASON aReason ) override {}

    int Main( const TOOL_EVENT& aEvent )
    {
        Activate();

        while( TOOL_EVENT* evt = Wait() )
        {
            if( evt->IsCancelInteractive() )
                break;
        }

        return 0;
    }

    int OnNotify( const TOOL_EVENT& aEvent )
    {
        m_notifyCalls++;
        m_lastNotifySawActive = IsToolActive();
        return 0;
    }

    int  m_notifyCalls = 0;
    bool m_lastNotifySawActive = false;

private:
    void setTransitions() override
    {
        Go( &ACTIVE_STATE_TOOL::Main, ACT_START_TOOL.MakeEvent() );
        Go( &ACTIVE_STATE_TOOL::OnNotify, ACT_NOTIFY_GLOBAL.MakeEvent() );
    }
};
} // namespace


BOOST_AUTO_TEST_SUITE( ToolManagerActiveState )

BOOST_AUTO_TEST_CASE( NotifyTransitionOnIdleToolIsNotActive )
{
    TOOL_MANAGER       mgr;
    ACTIVE_STATE_TOOL* tool = new ACTIVE_STATE_TOOL();

    mgr.SetEnvironment( nullptr, nullptr, nullptr, nullptr, nullptr );
    mgr.RegisterTool( tool );
    mgr.ResetTools( TOOL_BASE::RUN );

    BOOST_CHECK( !tool->IsToolActive() );

    // Dispatch a global AF_NOTIFY action while the tool has not been activated.
    mgr.RunAction( ACT_NOTIFY_GLOBAL, true );

    BOOST_REQUIRE_EQUAL( tool->m_notifyCalls, 1 );
    BOOST_CHECK( !tool->m_lastNotifySawActive );
    BOOST_CHECK( !tool->IsToolActive() );
}


BOOST_AUTO_TEST_CASE( NotifyTransitionReflectsActiveLifecycle )
{
    TOOL_MANAGER       mgr;
    ACTIVE_STATE_TOOL* tool = new ACTIVE_STATE_TOOL();

    mgr.SetEnvironment( nullptr, nullptr, nullptr, nullptr, nullptr );
    mgr.RegisterTool( tool );
    mgr.ResetTools( TOOL_BASE::RUN );

    // Activate the tool and wait in Main().
    mgr.RunAction( ACT_START_TOOL, true );
    BOOST_CHECK( tool->IsToolActive() );

    // While active, a nested AF_NOTIFY transition must see IsToolActive() == true.
    mgr.RunAction( ACT_NOTIFY_GLOBAL, true );
    BOOST_REQUIRE_EQUAL( tool->m_notifyCalls, 1 );
    BOOST_CHECK( tool->m_lastNotifySawActive );
    BOOST_CHECK( tool->IsToolActive() );

    // Exit Main() via cancel-interactive.
    mgr.ProcessEvent( TOOL_EVENT( TC_COMMAND, TA_CANCEL_TOOL ) );
    BOOST_CHECK( !tool->IsToolActive() );

    // After exiting, a subsequent AF_NOTIFY transition must see IsToolActive() == false.
    mgr.RunAction( ACT_NOTIFY_GLOBAL, true );
    BOOST_REQUIRE_EQUAL( tool->m_notifyCalls, 2 );
    BOOST_CHECK( !tool->m_lastNotifySawActive );
    BOOST_CHECK( !tool->IsToolActive() );
}

BOOST_AUTO_TEST_SUITE_END()
