/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/*
 * The routing plan overlay (pcbnew/backplane/plan_view_item.*):
 *  - its draws stay inside its own GAL layer's depth slice, behind the rest of that layer, so
 *    the router's drag preview and the selection (drawn on the same overlay layer) are never
 *    hidden under it, however large the plan;
 *  - "Show Routing Plan" off draws nothing over the board view (no plan, no "view only" tag),
 *    while plan view still draws it;
 *  - the plan actions' toolbar icons are registered images, not the "?" fallback.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <backplane/board_plan.h>
#include <backplane/plan_view_item.h>
#include <bitmaps/bitmap_info.h>
#include <board.h>
#include <gal/gal_display_options.h>
#include <gal/graphics_abstraction_layer.h>
#include <tool/action_manager.h>
#include <tool/tool_action.h>
#include <tools/pcb_actions.h>
#include <view/view.h>

#include <unordered_map>
#include <vector>


namespace
{

/// Records every depth it is set to and counts what it is asked to draw.
class DEPTH_RECORDING_GAL : public KIGFX::GAL
{
public:
    explicit DEPTH_RECORDING_GAL( KIGFX::GAL_DISPLAY_OPTIONS& aOptions ) :
            GAL( aOptions )
    {
    }

    void SetLayerDepth( double aLayerDepth ) override
    {
        m_depths.push_back( aLayerDepth );
        GAL::SetLayerDepth( aLayerDepth );
    }

    using GAL::DrawPolygon;
    using GAL::DrawPolyline;
    using GAL::DrawSegmentChain;

    void DrawLine( const VECTOR2D&, const VECTOR2D& ) override { m_draws++; }
    void DrawSegmentChain( const SHAPE_LINE_CHAIN&, double ) override { m_draws++; }
    void DrawSegmentChain( const std::vector<VECTOR2D>&, double ) override { m_draws++; }
    void DrawSegment( const VECTOR2D&, const VECTOR2D&, double ) override { m_draws++; }
    void DrawCircle( const VECTOR2D&, double ) override { m_draws++; }
    void DrawRectangle( const VECTOR2D&, const VECTOR2D& ) override { m_draws++; }
    void DrawPolygon( const std::deque<VECTOR2D>& ) override { m_draws++; }
    void DrawPolygon( const SHAPE_POLY_SET&, bool ) override { m_draws++; }
    void DrawPolygon( const SHAPE_LINE_CHAIN& ) override { m_draws++; }
    void DrawPolyline( const std::deque<VECTOR2D>& ) override { m_draws++; }
    void DrawPolyline( const SHAPE_LINE_CHAIN& ) override { m_draws++; }

    void Reset()
    {
        m_depths.clear();
        m_draws = 0;
    }

    std::vector<double> m_depths;
    int                 m_draws = 0;
};


/// A plan large enough that unbounded depth steps (a tenth each) leave the layer many times over.
BOARD_PLAN bigPlan()
{
    BOARD_PLAN plan;

    PLAN_LAYER layer;
    layer.layer = "F.Cu";
    plan.layers.push_back( layer );

    for( int ii = 0; ii < 200; ++ii )
    {
        PLAN_CORRIDOR c;
        c.id = "c" + std::to_string( ii );
        c.group = "g" + std::to_string( ii % 7 );
        c.layer = "F.Cu";
        c.order = ii;
        c.width = 500000;
        c.path = { VECTOR2I( 0, ii * 1000000 ), VECTOR2I( 20000000, ii * 1000000 ),
                   VECTOR2I( 30000000, ii * 1000000 + 10000000 ) };
        plan.corridors.push_back( c );
    }

    for( int ii = 0; ii < 20; ++ii )
    {
        PLAN_PLANE p;
        p.id = "p" + std::to_string( ii );
        p.net = "GND";
        p.layer = "F.Cu";
        p.priority = ii;
        int x = ii * 5000000;
        p.outline = { { VECTOR2I( x, 0 ), VECTOR2I( x + 4000000, 0 ), VECTOR2I( x + 4000000, 4000000 ),
                        VECTOR2I( x, 4000000 ) } };
        plan.planes.push_back( p );
    }

    return plan;
}


struct PLAN_DRAW_FIXTURE
{
    PLAN_DRAW_FIXTURE() :
            gal( options ),
            item( &board )
    {
        view.SetGAL( &gal );
        board.GetPlan() = bigPlan();
        item.SetActiveLayer( F_Cu );
        layer = item.ViewGetLayers().front();
        order = view.GetLayerOrder( layer );
    }

    void draw()
    {
        gal.Reset();
        gal.SetLayerDepth( order );   // as VIEW does before drawing the layer
        gal.Reset();
        item.ViewDraw( layer, &view );
    }

    KIGFX::GAL_DISPLAY_OPTIONS options;
    DEPTH_RECORDING_GAL        gal;
    KIGFX::VIEW                view;
    BOARD                      board;
    PLAN_VIEW_ITEM             item;
    int                        layer = 0;
    int                        order = 0;
};

} // namespace


BOOST_AUTO_TEST_SUITE( BackplanePlanViewItem )


BOOST_AUTO_TEST_CASE( DepthCursorStaysInTheFarHalfOfItsLayer )
{
    const double      layer = 12.0;
    PLAN_DEPTH_CURSOR cursor( layer );

    BOOST_CHECK_CLOSE( cursor.Start(), layer + PLAN_DEPTH_CURSOR::BACK, 1e-9 );

    double last = cursor.Start();

    for( int ii = 0; ii < 100000; ++ii )
    {
        double d = cursor.Advance();

        // Never nearer than the layer itself (that is where the drag preview and the
        // selection draw), never out of the layer's slice
        BOOST_REQUIRE_GT( d, layer );
        BOOST_REQUIRE_LT( d, layer + 0.5 );
        BOOST_REQUIRE_LE( d, last );
        last = d;
    }
}


// The regression: every depth the plan sets, in the board view and in plan view, stays behind
// the layer's own depth and inside its slice, with hundreds of corridors and planes.
BOOST_AUTO_TEST_CASE( PlanDrawsStayBehindItsLayer )
{
    PLAN_DRAW_FIXTURE f;

    for( bool planView : { false, true } )
    {
        BOOST_TEST_CONTEXT( "plan view " << planView )
        {
            f.item.SetPlanView( planView );
            f.draw();

            BOOST_CHECK_GT( f.gal.m_draws, 0 );
            BOOST_REQUIRE( !f.gal.m_depths.empty() );

            for( double d : f.gal.m_depths )
            {
                // The last depth is the scoped attributes putting the layer's depth back
                if( d == f.order )
                    continue;

                BOOST_REQUIRE_GT( d, f.order );
                BOOST_REQUIRE_LT( d, f.order + 0.5 );
            }

            BOOST_CHECK_EQUAL( f.gal.m_depths.back(), f.order );
        }
    }
}


BOOST_AUTO_TEST_CASE( HiddenPlanDrawsNothingOverTheBoard )
{
    PLAN_DRAW_FIXTURE f;

    f.item.SetPlanView( false );
    f.item.SetShown( true );
    f.draw();
    BOOST_CHECK_GT( f.gal.m_draws, 0 );

    // Hidden: no corridors, planes, labels or "view only" tag over the board view
    f.item.SetShown( false );
    f.draw();
    BOOST_CHECK_EQUAL( f.gal.m_draws, 0 );

    // Plan view is asked for, so it still draws the plan
    f.item.SetPlanView( true );
    f.draw();
    BOOST_CHECK_GT( f.gal.m_draws, 0 );
}


// Plan view's toolbar button showed "?": its icon had an enum entry and no image.
BOOST_AUTO_TEST_CASE( PlanActionIconsAreRegistered )
{
    std::unordered_map<BITMAPS, std::vector<BITMAP_INFO>> info;
    BuildBitmapInfo( info );

    for( const TOOL_ACTION* action : { &PCB_ACTIONS::planToggleView, &PCB_ACTIONS::planToggleShow } )
    {
        BOOST_TEST_CONTEXT( action->GetName() )
        {
            BOOST_REQUIRE( action->GetIcon() != BITMAPS::INVALID_BITMAP );

            auto it = info.find( action->GetIcon() );
            BOOST_REQUIRE( it != info.end() );

            bool light = false;
            bool dark = false;

            for( const BITMAP_INFO& bmp : it->second )
            {
                light |= bmp.theme == BITMAP_INFO::THEME::LIGHT && bmp.height == 24;
                dark |= bmp.theme == BITMAP_INFO::THEME::DARK && bmp.height == 24;
            }

            BOOST_CHECK( light );
            BOOST_CHECK( dark );
        }
    }
}


// No action anywhere names an icon without an image (the "?" on a toolbar or in a menu).
BOOST_AUTO_TEST_CASE( EveryActionIconIsRegistered )
{
    std::unordered_map<BITMAPS, std::vector<BITMAP_INFO>> info;
    BuildBitmapInfo( info );

    for( const TOOL_ACTION* action : ACTION_MANAGER::GetActionList() )
    {
        if( action->GetIcon() == BITMAPS::INVALID_BITMAP )
            continue;

        BOOST_CHECK_MESSAGE( info.count( action->GetIcon() ),
                             action->GetName() + " names an icon with no image" );
    }
}


BOOST_AUTO_TEST_SUITE_END()
