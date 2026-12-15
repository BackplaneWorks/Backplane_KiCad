/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */


/*
 * Sketch Route, the interactive side: ROUTER_TOOL::SketchRoute().
 *
 * One tool, three things the pointer does:
 *   - sweep across pads or ratsnest lines to pick the connections to route (the first stroke
 *     when nothing is picked yet, Shift+stroke after that);
 *   - draw the guide, freehand by dragging or point by point by clicking, shown as a ribbon as
 *     wide as the bundle will be;
 *   - look at the routes before they are on the board: accept, draw the guide again, change
 *     layer and see them again, or throw them away.
 *
 * Accepted routes are one undo step.  The tool stays active for the next bundle, with what was
 * left unrouted still picked.
 */

#include <chrono>
#include <memory>
#include <set>

#include <board.h>
#include <footprint.h>
#include <netclass.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_edit_frame.h>
#include <connectivity/connectivity_data.h>
#include <connectivity/connectivity_algo.h>
#include <ratsnest/ratsnest_data.h>
#include <gal/graphics_abstraction_layer.h>
#include <settings/color_settings.h>
#include <tool/tool_manager.h>
#include <tool/tools_holder.h>
#include <tools/pcb_actions.h>
#include <tools/pcb_selection_tool.h>
#include <view/view.h>
#include <view/view_controls.h>
#include <widgets/wx_infobar.h>
#include <widgets/wx_progress_reporters.h>

#include "router_tool.h"
#include "pns_kicad_iface.h"
#include "pns_node.h"
#include "pns_router.h"
#include "pns_segment.h"
#include "pns_sketch_router.h"
#include "pns_via.h"
#include "sketch_route_gesture.h"
#include "sketch_route_overlay.h"

#include <backplane/plan_view_item.h>
#include <pcb_draw_panel_gal.h>

using namespace KIGFX;


namespace
{

/// An unrouted connection the pointer can pick, with the board items at its ends
struct PICKABLE
{
    KIID m_a;
    KIID m_b;
};


/// One go of the router, kept until it is accepted or thrown away
struct ATTEMPT
{
    std::unique_ptr<PNS::SKETCH_ROUTER> m_router;
    PNS::NODE*                          m_branch = nullptr;
    PNS::SKETCH_ROUTER_STATS            m_stats;

    void Discard()
    {
        delete m_branch;
        m_branch = nullptr;
        m_router.reset();
    }
};


/// Half the smaller side of an item, as how far from its anchor the pointer still touches it
int touchRadius( const BOARD_CONNECTED_ITEM* aItem )
{
    if( !aItem || aItem->Type() != PCB_PAD_T )
        return 0;

    const BOX2I bbox = aItem->GetBoundingBox();

    return std::min( bbox.GetWidth(), bbox.GetHeight() ) / 2;
}

} // namespace


int ROUTER_TOOL::SketchRoute( const TOOL_EVENT& aEvent )
{
    PCB_EDIT_FRAME* frame = getEditFrame<PCB_EDIT_FRAME>();
    KIGFX::VIEW*    view = getView();
    VIEW_CONTROLS*  controls = getViewControls();
    const bool      interactive = aEvent.IsAction( &PCB_ACTIONS::routerSketchRoute );

    if( m_router->RoutingInProgress() )
        return 0;

    // The board items whose connections are picked, by ID: the router's own items come and go
    // with every resync
    std::vector<std::vector<KIID>> picks;

    {
        std::vector<KIID> selected;

        for( EDA_ITEM* item : m_toolMgr->GetTool<PCB_SELECTION_TOOL>()->GetSelection() )
        {
            // Footprints stand for their pads
            if( item->Type() == PCB_FOOTPRINT_T )
            {
                for( PAD* pad : static_cast<FOOTPRINT*>( item )->Pads() )
                    selected.push_back( pad->m_Uuid );
            }
            else if( dynamic_cast<BOARD_CONNECTED_ITEM*>( item ) )
            {
                selected.push_back( item->m_Uuid );
            }
        }

        if( !selected.empty() )
            picks.push_back( std::move( selected ) );
    }

    const bool hadSelection = !picks.empty();

    std::vector<PNS::SKETCH_CONNECTION> connections;

    // The board's time stamp the router's world was made from
    int syncedStamp = -1;

    // The ratsnest describes the board as it is now; make sure the router sees the same.  The
    // resync replaces every router item, so forget any we were holding on to.
    auto syncWorld =
            [&]()
            {
                // The tool only rebuilds its interface on a RUN reset, so after a board load it
                // can still point at the old board
                m_iface->SetBoard( board() );
                m_router->SyncWorld();
                m_startItem = nullptr;
                m_endItem = nullptr;
                syncedStamp = board()->GetTimeStamp();
            };

    auto collect =
            [&]()
            {
                std::vector<BOARD_CONNECTED_ITEM*> items;
                std::set<KIID>                     seen;

                for( const std::vector<KIID>& batch : picks )
                {
                    for( const KIID& id : batch )
                    {
                        if( !seen.insert( id ).second )
                            continue;

                        BOARD_ITEM* item = board()->ResolveItem( id, true );

                        if( BOARD_CONNECTED_ITEM* connected = dynamic_cast<BOARD_CONNECTED_ITEM*>( item ) )
                            items.push_back( connected );
                    }
                }

                connections = PNS::SKETCH_ROUTER::CollectConnections( board(), m_router->GetWorld(),
                                                                      items );
            };

    // Make the picks exactly the ends of the connections they stand for, so that picking more
    // adds to them (CollectConnections() prefers connections between picked items)
    auto picksFromConnections =
            [&]( const std::vector<PNS::SKETCH_CONNECTION>& aConnections )
            {
                picks.clear();

                std::vector<KIID> ends;

                for( const PNS::SKETCH_CONNECTION& conn : aConnections )
                {
                    if( conn.m_start && conn.m_start->Parent() && conn.m_end && conn.m_end->Parent() )
                    {
                        ends.push_back( conn.m_start->Parent()->m_Uuid );
                        ends.push_back( conn.m_end->Parent()->m_Uuid );
                    }
                }

                if( !ends.empty() )
                    picks.push_back( std::move( ends ) );
            };

    auto route =
            [&]( const SHAPE_LINE_CHAIN& aGuide ) -> ATTEMPT
            {
                ATTEMPT attempt;

                attempt.m_router = std::make_unique<PNS::SKETCH_ROUTER>( m_router );

                PNS::SKETCH_ROUTER_OPTIONS& options = attempt.m_router->Options();

                PNS::SKETCH_ROUTER::BoardConventions( board(), m_iface, options );
                options.m_boundary = board()->GetBoardEdgesBoundingBox();
                options.m_guide = aGuide;

                if( IsCopperLayer( frame->GetActiveLayer() ) )
                    options.m_preferredLayer = m_iface->GetPNSLayerFromBoardLayer( frame->GetActiveLayer() );

                // Most bundles are done before a dialog could be read: show one only for those
                // that are not
                using CLOCK = std::chrono::steady_clock;

                std::unique_ptr<WX_PROGRESS_REPORTER> reporter;
                const CLOCK::time_point               started = CLOCK::now();
                const int                             count = (int) connections.size();

                attempt.m_router->SetProgressCallback(
                        [&]( int aDone, int aTotal )
                        {
                            if( !reporter )
                            {
                                if( CLOCK::now() - started < std::chrono::milliseconds( 400 ) )
                                    return true;

                                reporter = std::make_unique<WX_PROGRESS_REPORTER>(
                                        frame, _( "Sketch Router" ), 1, PR_CAN_ABORT );
                                reporter->Report( wxString::Format( _( "Routing %d connections..." ),
                                                                    count ) );
                            }

                            reporter->SetCurrentProgress( aTotal > 0 ? double( aDone ) / aTotal : 0.0 );
                            return reporter->KeepRefreshing();
                        } );

                attempt.m_branch = attempt.m_router->Route( m_router->GetWorld(), connections );
                attempt.m_router->SetProgressCallback( nullptr );
                attempt.m_stats = attempt.m_router->Stats();

                return attempt;
            };

    auto commit =
            [&]( ATTEMPT& aAttempt )
            {
                if( aAttempt.m_branch )
                {
                    m_iface->SetCommitFlags( 0 );
                    m_router->CommitRouting( aAttempt.m_branch );
                    aAttempt.m_branch = nullptr;
                }

                aAttempt.m_router.reset();
            };

    auto summary =
            [&]( const PNS::SKETCH_ROUTER_STATS& aStats )
            {
                return wxString::Format( _( "Routed %d of %d connections with %d vias in %.1f s." ),
                                         aStats.m_routed, aStats.m_connections, aStats.m_vias,
                                         aStats.m_elapsedMs / 1000.0 );
            };

    if( !interactive )
    {
        // Autoroute Selected: no questions, the result goes straight onto the board
        if( !hadSelection )
        {
            frame->ShowInfoBarMsg( _( "Select the pads, footprints or tracks to route first." ) );
            return 0;
        }

        syncWorld();
        collect();

        if( connections.empty() )
        {
            frame->ShowInfoBarMsg( _( "The selection has no unrouted connections." ) );
            return 0;
        }

        ATTEMPT attempt = route( SHAPE_LINE_CHAIN() );
        const PNS::SKETCH_ROUTER_STATS stats = attempt.m_stats;

        commit( attempt );

        if( stats.m_routed < stats.m_connections )
            frame->ShowInfoBarWarning( summary( stats ), true );
        else
            frame->ShowInfoBarMsg( summary( stats ), true );

        return 0;
    }

    // Activate can reset PNS and replace both the interface and the world. Only
    // the picked UUIDs survive that reset. Collect router items and capture the
    // interface for cleanup after activation, never before it.
    SCOPED_TOOL_PUSHER tool( frame, aEvent );
    m_toolMgr->RunAction( ACTIONS::selectionClear );
    Activate();

    if( m_iface->GetBoard() != board() || !isWorldInSync() )
        syncWorld();
    else
    {
        m_startItem = nullptr;
        m_endItem = nullptr;
        syncedStamp = board()->GetTimeStamp();
    }

    collect();

    // With nothing to do for what was selected, the tool can still pick something else
    picksFromConnections( connections );
    collect();

    // Take the overlay away again however this ends
    SKETCH_ROUTE_OVERLAY overlay;
    ATTEMPT              preview;

    struct SESSION_GUARD
    {
        PCB_EDIT_FRAME*       m_frame;
        KIGFX::VIEW*          m_view;
        SKETCH_ROUTE_OVERLAY* m_overlay;
        PNS_KICAD_IFACE*      m_iface;
        ATTEMPT*              m_preview;
        bool                  m_planWasShown;

        ~SESSION_GUARD()
        {
            m_iface->EraseView();
            m_preview->Discard();
            m_view->Remove( m_overlay );
            m_frame->GetInfoBar()->Dismiss();
            m_frame->SetStatusText( wxEmptyString );

            if( m_planWasShown )
            {
                if( PLAN_VIEW_ITEM* plan = m_frame->GetCanvas()->GetPlanView() )
                {
                    plan->SetShown( true );
                    m_frame->GetCanvas()->RefreshPlan();
                }
            }
        }
    };

    // The routing plan's lanes and labels lie over the very copper being routed here, and are
    // not what this tool goes by; they come back when it ends
    bool planWasShown = false;

    if( PLAN_VIEW_ITEM* plan = frame->GetCanvas()->GetPlanView() )
    {
        if( plan->IsShown() && !plan->IsPlanView() )
        {
            planWasShown = true;
            plan->SetShown( false );
            frame->GetCanvas()->RefreshPlan();
        }
    }

    SESSION_GUARD guard{ frame, view, &overlay, m_iface, &preview, planWasShown };

    view->Add( &overlay );

    controls->ShowCursor( true );
    controls->ForceCursorPosition( false );
    frame->GetCanvas()->SetCurrentCursor( KICURSOR::PENCIL );

    // Every unrouted connection of the board, for the pointer to pick from
    std::vector<SKETCH_GESTURE::RATLINE> ratlines;
    std::vector<PICKABLE>                pickables;

    auto collectPickables =
            [&]()
            {
                ratlines.clear();
                pickables.clear();

                std::shared_ptr<CONNECTIVITY_DATA> connectivity = board()->GetConnectivity();

                for( unsigned netCode = 1; netCode < board()->GetNetCount(); netCode++ )
                {
                    RN_NET* net = connectivity->GetRatsnestForNet( netCode );

                    if( !net )
                        continue;

                    for( const CN_EDGE& edge : net->GetEdges() )
                    {
                        std::shared_ptr<const CN_ANCHOR> source = edge.GetSourceNode();
                        std::shared_ptr<const CN_ANCHOR> target = edge.GetTargetNode();

                        if( !source || source->Dirty() || !target || target->Dirty() )
                            continue;

                        if( !source->Valid() || !target->Valid() )
                            continue;

                        if( !source->Parent() || !target->Parent() )
                            continue;

                        SKETCH_GESTURE::RATLINE line;
                        line.m_a = source->Pos();
                        line.m_b = target->Pos();
                        line.m_radiusA = touchRadius( source->Parent() );
                        line.m_radiusB = touchRadius( target->Parent() );

                        ratlines.push_back( line );
                        pickables.push_back( { source->Parent()->m_Uuid, target->Parent()->m_Uuid } );
                    }
                }
            };

    collectPickables();

    enum class PHASE { SKETCH, PREVIEW };
    enum class STROKE { NONE, PICK, GUIDE };

    PHASE                 phase = PHASE::SKETCH;
    STROKE                stroke = STROKE::NONE;
    std::vector<VECTOR2I> guidePoints;      // the guide so far
    std::vector<VECTOR2I> pickStroke;       // the sweep being drawn
    std::vector<int>      strokeHits;       // pickables the sweep has met, in order
    std::set<int>         strokeHitSet;
    SHAPE_LINE_CHAIN      routedGuide;      // the guide of the routes on show
    wxString              lastResult;       // what the last accepted bundle came to

    // A double click is a click, a double click and a click again: once one of them has been
    // acted on, the rest of it is not another answer
    using CLOCK = std::chrono::steady_clock;

    CLOCK::time_point quietUntil = CLOCK::now();

    auto hush =
            [&]()
            {
                quietUntil = CLOCK::now() + std::chrono::milliseconds( 350 );
            };

    // Half the width of the band the picked connections' tracks take side by side
    auto ribbonHalfWidth =
            [&]()
            {
                std::vector<int> widths;
                std::vector<int> clearances;

                for( const PNS::SKETCH_CONNECTION& conn : connections )
                {
                    BOARD_CONNECTED_ITEM* item =
                            dynamic_cast<BOARD_CONNECTED_ITEM*>( conn.m_start->Parent() );
                    NETCLASS* netClass = item ? item->GetEffectiveNetClass() : nullptr;

                    if( !netClass )
                        continue;

                    widths.push_back( std::max( 0, netClass->GetTrackWidth() ) );
                    clearances.push_back( std::max( 0, netClass->GetClearance() ) );
                }

                return SKETCH_GESTURE::RibbonHalfWidth( widths, clearances );
            };

    auto links =
            [&]( const std::vector<int>* aOnly )
            {
                std::vector<SKETCH_ROUTE_OVERLAY::LINK> result;

                if( aOnly )
                {
                    for( int index : *aOnly )
                    {
                        if( index >= 0 && index < (int) connections.size() )
                            result.push_back( { connections[index].m_startPos, connections[index].m_endPos } );
                    }
                }
                else
                {
                    for( const PNS::SKETCH_CONNECTION& conn : connections )
                        result.push_back( { conn.m_startPos, conn.m_endPos } );
                }

                return result;
            };

    // What the user is at: said once in the bar above the board, the keys that are not the
    // main one in the status bar, and a few words beside the pointer
    enum class STEP { NONE, PICK, GUIDE, REVIEW };

    STEP     shownStep = STEP::NONE;
    wxString shownKeys;

    auto announce =
            [&]( STEP aStep, const wxString& aKeys )
            {
                if( aStep != shownStep )
                {
                    shownStep = aStep;

                    switch( aStep )
                    {
                    case STEP::PICK:
                        frame->ShowInfoBarMsg( _( "Step 1 of 3 · Pick: sweep across the pads or "
                                                  "ratsnest lines to route" ) );
                        break;

                    case STEP::GUIDE:
                        frame->ShowInfoBarMsg( _( "Step 2 of 3 · Guide: drag or click the path "
                                                  "the tracks should take, then Enter" ) );
                        break;

                    case STEP::REVIEW:
                        frame->ShowInfoBarMsg( _( "Step 3 of 3 · Review: Enter keeps the routes, "
                                                  "Esc discards them" ) );
                        break;

                    case STEP::NONE:
                        break;
                    }
                }

                if( aKeys != shownKeys )
                {
                    shownKeys = aKeys;
                    frame->SetStatusText( aKeys );
                }
            };

    auto refresh =
            [&]( const VECTOR2I& aCursor )
            {
                wxString  hud;
                const int count = (int) connections.size();

                if( IsCopperLayer( frame->GetActiveLayer() ) )
                    overlay.SetRibbonColor( frame->GetColorSettings()->GetColor( frame->GetActiveLayer() ) );

                if( phase == PHASE::PREVIEW )
                {
                    const PNS::SKETCH_ROUTER_STATS& stats = preview.m_stats;

                    overlay.SetPicked( {} );
                    overlay.SetFailed( links( &stats.m_failed ) );
                    overlay.SetPickStroke( {} );
                    overlay.SetGuide( routedGuide, 0, true );

                    if( stats.m_routed > 0 )
                    {
                        hud = wxString::Format( _( "%d of %d routed" ), stats.m_routed,
                                                stats.m_connections );

                        if( stats.m_vias > 0 )
                            hud += wxString::Format( _( "  ·  %d vias" ), stats.m_vias );
                    }
                    else
                    {
                        hud = _( "No way found" );
                    }

                    wxString keys = wxString::Format( _( "%s in %.1f s  ·  Drag: new guide  ·  "
                                                         "Layer keys: reroute there  ·  "
                                                         "Backspace: redraw the guide" ),
                                                      frame->MessageTextFromValue( (double) stats.m_length ),
                                                      stats.m_elapsedMs / 1000.0 );

                    if( stats.m_timedOut )
                        keys = _( "Out of time, the rest is left unrouted  ·  " ) + keys;

                    announce( STEP::REVIEW, keys );
                }
                else
                {
                    // A freehand stroke is shown as the guide it will become, which also keeps
                    // the ribbon cheap to build on every move
                    SHAPE_LINE_CHAIN guide;

                    if( stroke == STROKE::GUIDE )
                    {
                        guide = SKETCH_GESTURE::Simplify( guidePoints, KiROUND( view->ToWorld( 4.0 ) ) );
                    }
                    else
                    {
                        for( const VECTOR2I& pt : guidePoints )
                            guide.Append( pt );

                        if( stroke == STROKE::NONE && !guidePoints.empty() )
                            guide.Append( aCursor );
                    }

                    std::vector<SKETCH_ROUTE_OVERLAY::LINK> picked = links( nullptr );

                    for( int index : strokeHits )
                        picked.push_back( { ratlines[index].m_a, ratlines[index].m_b } );

                    overlay.SetPicked( std::move( picked ) );
                    overlay.SetFailed( {} );
                    overlay.SetPickStroke( pickStroke );
                    overlay.SetGuide( guide, ribbonHalfWidth() );

                    if( stroke == STROKE::PICK )
                    {
                        hud = wxString::Format( _( "%d picked" ), count + (int) strokeHits.size() );
                        announce( STEP::PICK, _( "Release to pick  ·  Shift+sweep adds to the pick" ) );
                    }
                    else if( count == 0 )
                    {
                        if( ratlines.empty() )
                            hud = _( "Nothing left to route" );
                        else if( !lastResult.IsEmpty() )
                            hud = lastResult;

                        announce( STEP::PICK, _( "Sweep: pick  ·  Esc: leave Sketch Route" ) );
                    }
                    else
                    {
                        hud = wxString::Format( _( "%d picked  ·  %s" ), count,
                                                board()->GetLayerName( frame->GetActiveLayer() ) );

                        announce( STEP::GUIDE,
                                  guidePoints.empty()
                                          ? _( "Enter: route without a guide  ·  Shift+sweep: pick "
                                               "more  ·  Backspace: unpick" )
                                          : _( "Enter or double-click: route  ·  Backspace: remove "
                                               "the last point" ) );
                    }
                }

                // Nothing in the way of the line while it is being drawn
                if( stroke == STROKE::GUIDE )
                    hud.clear();

                overlay.SetHud( hud, aCursor );
                view->Update( &overlay );
            };

    auto discardPreview =
            [&]()
            {
                m_iface->EraseView();
                preview.Discard();
                overlay.SetPreview( {}, {} );
                routedGuide.Clear();
                phase = PHASE::SKETCH;
            };

    // Route what is picked along aGuide and put the result on show
    auto showRoutes =
            [&]( const SHAPE_LINE_CHAIN& aGuide )
            {
                discardPreview();

                // Something else may have changed the board since the picks were made
                if( board()->GetTimeStamp() != syncedStamp )
                {
                    syncWorld();
                    collect();
                    collectPickables();
                }

                if( connections.empty() )
                    return;

                preview = route( aGuide );
                routedGuide = aGuide;
                phase = PHASE::PREVIEW;

                if( preview.m_branch )
                {
                    PNS::NODE::ITEM_VECTOR removed;
                    PNS::NODE::ITEM_VECTOR added;

                    preview.m_branch->GetUpdatedItems( removed, added );

                    std::vector<SKETCH_ROUTE_OVERLAY::TRACK> tracks;
                    std::vector<SKETCH_ROUTE_OVERLAY::VIA>   vias;

                    for( PNS::ITEM* item : added )
                    {
                        m_iface->DisplayItem( item, -1 );

                        if( item->OfKind( PNS::ITEM::SEGMENT_T ) )
                        {
                            const PNS::SEGMENT* seg = static_cast<const PNS::SEGMENT*>( item );

                            tracks.push_back( { seg->Seg(), seg->Width() } );
                        }
                        else if( item->OfKind( PNS::ITEM::VIA_T ) )
                        {
                            const PNS::VIA* via = static_cast<const PNS::VIA*>( item );

                            vias.push_back( { via->Pos(), via->Diameter( via->Layers().Start() ) } );
                        }
                    }

                    // Lit up, so that what Enter would add stands apart from the board's tracks
                    overlay.SetPreview( std::move( tracks ), std::move( vias ) );
                }
            };

    auto guideChain =
            [&]()
            {
                SHAPE_LINE_CHAIN chain;

                for( const VECTOR2I& pt : guidePoints )
                {
                    if( chain.PointCount() == 0 || chain.CLastPoint() != pt )
                        chain.Append( pt );
                }

                // Too short to be a guide; route without one
                if( chain.PointCount() < 2 )
                    chain.Clear();

                return chain;
            };

    auto accept =
            [&]()
            {
                const PNS::SKETCH_ROUTER_STATS stats = preview.m_stats;

                // What was left unrouted stays picked for another guide
                std::vector<PNS::SKETCH_CONNECTION> left;

                for( int index : stats.m_failed )
                {
                    if( index >= 0 && index < (int) connections.size() )
                        left.push_back( connections[index] );
                }

                picksFromConnections( left );

                m_iface->EraseView();
                commit( preview );
                overlay.SetPreview( {}, {} );
                routedGuide.Clear();
                guidePoints.clear();
                phase = PHASE::SKETCH;
                lastResult = wxString::Format( _( "%d of %d routed" ), stats.m_routed,
                                               stats.m_connections );

                syncWorld();
                collect();
                collectPickables();
            };

    auto addStrokeHits =
            [&]( const VECTOR2I& aFrom, const VECTOR2I& aTo )
            {
                const int brush = KiROUND( view->ToWorld( 6.0 ) );

                for( int index : SKETCH_GESTURE::Sweep( { aFrom, aTo }, ratlines, brush ) )
                {
                    if( strokeHitSet.insert( index ).second )
                        strokeHits.push_back( index );
                }
            };

    auto finishPick =
            [&]()
            {
                if( !strokeHits.empty() )
                {
                    std::vector<KIID> batch;

                    for( int index : strokeHits )
                    {
                        batch.push_back( pickables[index].m_a );
                        batch.push_back( pickables[index].m_b );
                    }

                    picks.push_back( std::move( batch ) );
                    collect();
                }

                pickStroke.clear();
                strokeHits.clear();
                strokeHitSet.clear();
                stroke = STROKE::NONE;
            };

    refresh( controls->GetMousePosition() );

    while( TOOL_EVENT* evt = Wait() )
    {
        frame->GetCanvas()->SetCurrentCursor( KICURSOR::PENCIL );

        const VECTOR2I cursor = controls->GetMousePosition();

        // Freehand points closer than a few pixels add nothing but noise
        const double minStep = view->ToWorld( 8.0 );

        if( evt->IsCancelInteractive() )
        {
            // Esc steps back before it leaves: out of the preview, then out of the guide
            if( phase == PHASE::PREVIEW )
            {
                discardPreview();
            }
            else if( stroke != STROKE::NONE || !guidePoints.empty() )
            {
                guidePoints.clear();
                pickStroke.clear();
                strokeHits.clear();
                strokeHitSet.clear();
                stroke = STROKE::NONE;
            }
            else
            {
                break;
            }

            refresh( cursor );
        }
        else if( evt->IsActivate() )
        {
            break;
        }
        else if( evt->IsMotion() )
        {
            refresh( cursor );
        }
        else if( evt->IsDrag( BUT_LEFT ) )
        {
            if( stroke == STROKE::NONE )
            {
                const VECTOR2I origin = KiROUND( evt->DragOrigin() );

                // A drag over the preview starts the guide again
                if( phase == PHASE::PREVIEW )
                    discardPreview();

                if( connections.empty() || evt->Modifier( MD_SHIFT ) )
                {
                    stroke = STROKE::PICK;
                    pickStroke = { origin };
                    addStrokeHits( origin, origin );
                }
                else
                {
                    stroke = STROKE::GUIDE;
                    guidePoints = { origin };
                }
            }

            if( stroke == STROKE::PICK )
            {
                if( ( cursor - pickStroke.back() ).EuclideanNorm() > minStep / 2 )
                {
                    addStrokeHits( pickStroke.back(), cursor );
                    pickStroke.push_back( cursor );
                }
            }
            else if( ( cursor - guidePoints.back() ).EuclideanNorm() > minStep )
            {
                guidePoints.push_back( cursor );
            }

            refresh( cursor );
        }
        else if( evt->IsMouseUp( BUT_LEFT ) && stroke == STROKE::PICK )
        {
            addStrokeHits( pickStroke.back(), cursor );
            finishPick();
            refresh( cursor );
        }
        else if( evt->IsMouseUp( BUT_LEFT ) && stroke == STROKE::GUIDE )
        {
            // A freehand guide is finished by letting go
            guidePoints.push_back( cursor );
            stroke = STROKE::NONE;

            SHAPE_LINE_CHAIN guide = SKETCH_GESTURE::Simplify( guidePoints, KiROUND( view->ToWorld( 4.0 ) ) );

            guidePoints.clear();

            if( guide.PointCount() >= 2 )
                showRoutes( guide );

            refresh( cursor );
        }
        else if( ( evt->IsClick( BUT_LEFT ) || evt->IsDblClick( BUT_LEFT ) )
                 && CLOCK::now() < quietUntil )
        {
            // The tail of a double click that has had its answer
        }
        else if( evt->IsClick( BUT_LEFT ) )
        {
            if( phase == PHASE::PREVIEW )
            {
                if( preview.m_branch )
                {
                    accept();
                    hush();
                }
            }
            else if( connections.empty() || evt->Modifier( MD_SHIFT ) )
            {
                // A click picks what is under it
                addStrokeHits( cursor, cursor );
                finishPick();
            }
            else if( guidePoints.empty() || guidePoints.back() != cursor )
            {
                guidePoints.push_back( cursor );
            }

            refresh( cursor );
        }
        else if( evt->IsDblClick( BUT_LEFT ) || evt->IsAction( &ACTIONS::cursorDblClick )
                 || evt->IsAction( &ACTIONS::cursorClick )   // Enter
                 || evt->IsAction( &ACTIONS::finishInteractive ) )
        {
            if( phase == PHASE::PREVIEW )
            {
                if( preview.m_branch )
                    accept();
            }
            else if( !connections.empty() )
            {
                const SHAPE_LINE_CHAIN guide = guideChain();

                guidePoints.clear();
                showRoutes( guide );
            }

            if( evt->IsDblClick( BUT_LEFT ) )
                hush();

            refresh( cursor );
        }
        else if( evt->IsAction( &ACTIONS::redo ) )
        {
            // The board has to stay as it was while the tool holds routes or a guide for it
            if( phase == PHASE::PREVIEW || stroke != STROKE::NONE || !guidePoints.empty() )
                wxBell();
            else
                evt->SetPassEvent();
        }
        else if( evt->IsAction( &PCB_ACTIONS::routerUndoLastSegment )
                 || evt->IsAction( &ACTIONS::doDelete ) || evt->IsAction( &ACTIONS::undo ) )
        {
            // One step back: the routes on show, then the guide's last point, then the last pick
            if( phase == PHASE::PREVIEW )
            {
                const SHAPE_LINE_CHAIN guide = routedGuide;

                discardPreview();

                for( int i = 0; i < guide.PointCount(); i++ )
                    guidePoints.push_back( guide.CPoint( i ) );
            }
            else if( !guidePoints.empty() )
            {
                guidePoints.pop_back();
            }
            else if( !picks.empty() )
            {
                picks.pop_back();
                collect();
            }
            else if( evt->IsAction( &ACTIONS::undo ) )
            {
                // Nothing of the tool's own left to take back: the board's undo it is.  The
                // world is rebuilt from what that leaves.
                evt->SetPassEvent();
            }

            refresh( cursor );
        }
        else if( evt->IsAction( &PCB_ACTIONS::layerChanged ) )
        {
            // The bundle keeps to the active layer: show it there
            if( phase == PHASE::PREVIEW )
                showRoutes( SHAPE_LINE_CHAIN( routedGuide ) );

            refresh( cursor );
            evt->SetPassEvent();
        }
        else
        {
            evt->SetPassEvent();
        }

        // An undo, or anything else that changed the board under the tool: start from what is
        // there now
        if( phase == PHASE::SKETCH && stroke == STROKE::NONE && board()->GetTimeStamp() != syncedStamp )
        {
            syncWorld();
            collect();
            collectPickables();
            refresh( cursor );
        }
    }

    return 0;
}
