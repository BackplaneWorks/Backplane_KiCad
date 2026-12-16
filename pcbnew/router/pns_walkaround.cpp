/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
 *
 * Copyright (C) 2013-2014 CERN
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * Author: Tomasz Wlostowski <tomasz.wlostowski@cern.ch>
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

#include <algorithm>
#include <chrono>
#include <map>
#include <optional>

#include <advanced_config.h>
#include <core/typeinfo.h>
#include <geometry/shape_line_chain.h>

#include "pns_walkaround.h"
#include "pns_optimizer.h"
#include "pns_router.h"
#include "pns_debug_decorator.h"
#include "pns_solid.h"
#include "time_limit.h"


namespace PNS {

// Margin clusters stay under about 1500 items on dense boards, while a joined BGA field passes 6000
static constexpr size_t MaxMarginClusterItems = 2048;

// A negative override hands collision checks back to the rule clearance
static constexpr int RuleClearanceOverride = -1;

void WALKAROUND::SetCollisionFilter( COLLISION_FILTER_FUNC aFilter )
{
    m_collisionFilter = aFilter;
}

void WALKAROUND::start( const LINE& aInitialPath )
{
    m_iteration = 0;
    for( int pol = 0 ; pol < MaxWalkPolicies; pol++)
    {
        m_currentResult.status[ pol ] = ST_IN_PROGRESS;
        m_currentResult.lines[ pol ] = aInitialPath;
        m_currentResult.lines[ pol ].ClearLinks();
    }
}


NODE::OPT_OBSTACLE WALKAROUND::nearestObstacle( const LINE& aPath, NODE::SEGMENT_CONTACTS* aCache )
{
    COLLISION_SEARCH_OPTIONS opts;

    opts.m_kindMask = m_itemMask;

    if( ! m_restrictedSet.empty() )
    {
        opts.m_filter = [ this ] ( const ITEM* item, const ITEM* aRef ) -> bool
        {
            if( m_restrictedSet.find( item ) != m_restrictedSet.end() )
                return true;
            return false;
        };
    }
    else 
    {
        opts.m_filter = m_collisionFilter;
        opts.m_overrideClearance = m_overrideClearance;
    }

    opts.m_useClearanceEpsilon = false;
    // Allow for integer rounding in walkaround hulls
    opts.m_hullRoundingTolerance = HULL_ROUNDING_TOLERANCE_IU;
    
    return m_world->NearestObstacle( &aPath, opts, aCache );
}


void WALKAROUND::RestrictToCluster( bool aEnabled, const TOPOLOGY::CLUSTER& aCluster )
{
    m_restrictedVertices.clear();
    m_restrictedSet.clear();

    if( aEnabled )
    {
        for( ITEM* item : aCluster.m_items )
        {
            m_restrictedSet.insert( item );

            if ( item->HasHole() )
                m_restrictedSet.insert( item->Hole() );
        }
    }

    for( ITEM* item : aCluster.m_items )
    {
        if( SOLID* solid = dyn_cast<SOLID*>( item ) )
            m_restrictedVertices.push_back( solid->Anchor( 0 ) );
    }
}

/*
static wxString policy2string ( WALKAROUND::WALK_POLICY policy )
{
    switch(policy)
    {
        case WALKAROUND::WP_CCW: return wxT("ccw");
        case WALKAROUND::WP_CW: return wxT("cw");
        case WALKAROUND::WP_SHORTEST: return wxT("shortest");
    }
    return wxT("?");
}
*/

// A straight-segment path cannot enter a hull if every segment misses its
// bounding box, expanded to include the integer edge and intersection tolerances.
static bool missesHull( const SHAPE_LINE_CHAIN& aPath, const SHAPE_LINE_CHAIN& aHull )
{
    if( aHull.PointCount() < 3 || !aHull.IsClosed() || aHull.ArcCount() )
        return false;

    const BOX2I box = aHull.BBox();
    const auto& points = aPath.CPoints();

    for( size_t i = 1; i < points.size(); ++i )
    {
        const VECTOR2I& a = points[i - 1];
        const VECTOR2I& b = points[i];

        if( std::max( a.x, b.x ) >= int64_t( box.GetLeft() ) - 2
            && std::min( a.x, b.x ) <= int64_t( box.GetRight() ) + 2
            && std::max( a.y, b.y ) >= int64_t( box.GetTop() ) - 2
            && std::min( a.y, b.y ) <= int64_t( box.GetBottom() ) + 2 )
        {
            return false;
        }
    }

    return true;
}


// The world and routing policy are fixed only for the duration of Route(). Bind the
// cached results to that call so that no branch, edit or new cursor move can reuse them.
struct WALKAROUND::ROUTE_CACHE
{
    struct WALK
    {
        bool                   cw;
        std::vector<ITEM*>     obstacles;
        std::vector<VECTOR2I>  input;
        SHAPE_LINE_CHAIN       output;
    };

    std::map<ROUTER::CLUSTER_OVERFLOW_SET::key_type, TOPOLOGY::CLUSTER> clusters;
    struct NEAREST
    {
        std::vector<VECTOR2I> input;
        ITEM*                 item;
        int                   clearance;
    };

    NODE::SEGMENT_CONTACTS contacts;
    std::vector<NEAREST> nearest;
    std::vector<WALK>    walks;
};


bool WALKAROUND::singleStep( ROUTE_CACHE& aCache )
{
    const bool debug = Dbg() && Dbg()->IsDebugEnabled();
    const bool reuse = !debug && !m_collisionFilter && !m_overrideClearance;
    TOPOLOGY topo( m_world );
    TOPOLOGY::CLUSTER pendingClusters[MaxWalkPolicies];
    const ITEM*       clusterSeed[MaxWalkPolicies] = {};
    int               clusterMargins[MaxWalkPolicies] = {};
    COLLISION_SEARCH_OPTIONS opts;

    opts.m_overrideClearance = m_overrideClearance;

    for( int i = 0; i < MaxWalkPolicies; i++ )
    {
        if( !m_enabledPolicies[i] )
            continue;

        auto& line = m_currentResult.lines[ i ];
        auto& status = m_currentResult.status[ i ];

        PNS_DBG( Dbg(), AddItem, &line, WHITE, 10000, wxString::Format( "current (policy %d, stat %d)", i, status ) );

        if( status != ST_IN_PROGRESS )
            continue;

        NODE::OPT_OBSTACLE obstacle;
        const bool canReuse = reuse && !line.CLine().ArcCount() && !line.CLine().IsClosed();

        if( canReuse )
        {
            for( const auto& hit : aCache.nearest )
            {
                if( hit.input == line.CLine().CPoints() )
                {
                    obstacle.emplace();
                    obstacle->m_item = hit.item;
                    obstacle->m_clearance = hit.clearance;
                    break;
                }
            }
        }

        if( !obstacle )
        {
            obstacle = nearestObstacle( line, canReuse ? &aCache.contacts : nullptr );

            if( canReuse && obstacle && aCache.nearest.size() < 32 )
            {
                aCache.nearest.push_back( { line.CLine().CPoints(), obstacle->m_item,
                                            obstacle->m_clearance } );
            }
        }

        if( !obstacle )
        {

            m_currentResult.status[ i ] = ST_DONE;
            PNS_DBG( Dbg(), Message,  wxString::Format( "no-more-colls pol %d st %d", i, status ) );

            continue;
        }


        int clusterMargin = 2 * obstacle->m_clearance + line.Width() ;

        // Reuse an already-assembled cluster when multiple walkaround policies hit the same
        // obstacle with the same cluster margin in the same step.
        int reusedFrom = -1;

        for( int j = 0; j < i; ++j )
        {
            if( clusterSeed[j] == obstacle->m_item && clusterMargins[j] == clusterMargin )
            {
                reusedFrom = j;
                break;
            }
        }

        if( reusedFrom >= 0 )
        {
            pendingClusters[i] = pendingClusters[reusedFrom];
            clusterSeed[i] = obstacle->m_item;
            clusterMargins[i] = clusterMargin;
        }
        else if( m_useClustering )
        {
            // In dense pad fields the margin joins whole BGAs into one cluster, and walking its
            // thousands of hulls on every step freezes routing. Rule clearance keeps them local
            ROUTER::CLUSTER_OVERFLOW_SET& sessionOverflows = Router()->ClusterOverflowCache();
            const auto overflowKey = std::make_tuple( static_cast<const ITEM*>( obstacle->m_item ), line.Layer(),
                                                      line.Net(), clusterMargin );
            auto previous = aCache.clusters.find( overflowKey );

            if( previous != aCache.clusters.end() )
            {
                pendingClusters[i] = previous->second;
                clusterSeed[i] = obstacle->m_item;
                clusterMargins[i] = clusterMargin;
                continue;
            }

            bool overflows = sessionOverflows.count( overflowKey ) || m_overflowObstacles.count( overflowKey );

            if( !overflows )
            {
                pendingClusters[ i ] = topo.AssembleCluster( obstacle->m_item, line.Layer(), 0.0, line.Net(),
                                                             clusterMargin, MaxMarginClusterItems, m_timeLimit );

                if( m_timeLimit && m_timeLimit->Expired() )
                {
                    m_currentResult.status[i] = ST_STUCK;
                    return false;
                }

                if( pendingClusters[ i ].m_truncated )
                {
                    NODE* root = Router()->GetWorld();
                    auto  inRoot = [root]( const ITEM* aItem )
                    {
                        return aItem->BelongsTo( root );
                    };

                    // An overflow reached through branch items, such as a dragged track, ends with this run
                    bool rootOnly = inRoot( obstacle->m_item )
                                    && std::all_of( pendingClusters[i].m_items.begin(),
                                                    pendingClusters[i].m_items.end(), inRoot );

                    overflows = true;
                    ( rootOnly ? sessionOverflows : m_overflowObstacles ).insert( overflowKey );
                }
            }

            if( overflows )
            {
                pendingClusters[ i ] = topo.AssembleCluster( obstacle->m_item, line.Layer(), 0.0, line.Net(),
                                                             RuleClearanceOverride, 0, m_timeLimit );

                if( m_timeLimit && m_timeLimit->Expired() )
                {
                    m_currentResult.status[i] = ST_STUCK;
                    return false;
                }
            }

            if( reuse && !pendingClusters[i].m_truncated && aCache.clusters.size() < 32 )
                aCache.clusters.emplace( overflowKey, pendingClusters[i] );

            clusterSeed[i] = obstacle->m_item;
            clusterMargins[i] = clusterMargin;
        }
        else
        {
            pendingClusters[ i ].m_key = nullptr;
            pendingClusters[ i ].m_items = { obstacle->m_item };
            clusterSeed[i] = obstacle->m_item;
            clusterMargins[i] = clusterMargin;
        }

        PNS_DBG( Dbg(), AddItem, obstacle->m_item, BLUE, 10000, wxString::Format( "col-item owner-depth %d cl-items=%d cl-margin=%d", static_cast<const NODE*>( obstacle->m_item->Owner() )->Depth(), (int) pendingClusters[i].m_items.size(), clusterMargin ) );

    }

    DIRECTION_45::CORNER_MODE cornerMode = Settings().GetCornerMode();

    auto processCluster = [ & ] ( TOPOLOGY::CLUSTER& aCluster, LINE& aLine, bool aCw ) -> bool
    {
        using namespace std::chrono;
        auto start_time = steady_clock::now();

        int timeout_ms = ADVANCED_CFG::GetCfg().m_PNSProcessClusterTimeout;

        PNS_DBG( Dbg(), BeginGroup, wxString::Format( "cluster-details [cw %d]", aCw?1:0 ), 1 );

        // Every policy starts from the same LINE and changes only its shape. For
        // straight, open paths the vertices and walk direction fully describe it.
        const bool canReuse = reuse && !aLine.CLine().ArcCount() && !aLine.CLine().IsClosed();
        std::vector<VECTOR2I> input;

        if( canReuse )
        {
            for( const auto& walk : aCache.walks )
            {
                if( walk.cw == aCw && walk.input == aLine.CLine().CPoints()
                    && walk.obstacles == aCluster.m_items )
                {
                    if( m_timeLimit && m_timeLimit->Expired() )
                        return false;

                    aLine.SetShape( walk.output );
                    return true;
                }
            }

            if( aCache.walks.size() < 16 )
                input = aLine.CLine().CPoints();
        }

        bool simple = false;
        bool simplified = false;

        for( auto& clItem : aCluster.m_items )
        {
            // Check for wallclock timeout
            // Emprically, 100ms seems to be about where you're not going to find a valid path
            // if you haven't found it by then.  This allows the user to adjust their mouse position
            // to get a better path without waiting too long.
            auto now = steady_clock::now();
            auto elapsed = duration_cast<milliseconds>( now - start_time ).count();

            if( ( m_timeLimit && m_timeLimit->Expired() ) || elapsed > timeout_ms )
            {
                PNS_DBG( Dbg(), Message, wxString::Format( "processCluster timeout after %d ms", timeout_ms ) );
                PNS_DBGN( Dbg(), EndGroup );
                return false;
            }

            int clearance = m_world->GetClearance( clItem, &aLine, false, opts );
            const SHAPE_LINE_CHAIN& cachedHull = m_world->GetRuleResolver()->HullCache(
                    clItem, clearance, aLine.Width(), aLine.Layer() );

            SHAPE_LINE_CHAIN        simplifiedHull;
            const SHAPE_LINE_CHAIN* hullPtr = &cachedHull;

            if( cornerMode == DIRECTION_45::MITERED_90 || cornerMode == DIRECTION_45::ROUNDED_90 )
            {
                BOX2I bbox = cachedHull.BBox();
                simplifiedHull.Append( bbox.GetLeft(),  bbox.GetTop()    );
                simplifiedHull.Append( bbox.GetRight(), bbox.GetTop()    );
                simplifiedHull.Append( bbox.GetRight(), bbox.GetBottom() );
                simplifiedHull.Append( bbox.GetLeft(),  bbox.GetBottom() );
                simplifiedHull.SetClosed( true );
                hullPtr = &simplifiedHull;
            }

            SHAPE_LINE_CHAIN walkedPath;

            const SHAPE_LINE_CHAIN& path = aLine.CLine();

            if( !simplified )
            {
                int count = path.PointCount();
                aLine.Line().Simplify2();

                // Simplify2 only removes points. Once it removes none the exact
                // same path needs no further passes until the next SetShape.
                simplified = count == path.PointCount() && !path.ArcCount();

                if( !simplified )
                    simple = false;
            }

            // With no splits and no hull contact the graph is just the path in order.
            // Retain the graph traversal for arcs, loops, degenerate paths, the iteration
            // guard and debug decoration. Cache the simplicity proof by exact coordinates.
            if( !debug && path.PointCount() >= 2 && path.PointCount() < 1000
                && !path.IsClosed() && !path.ArcCount() && missesHull( path, *hullPtr ) )
            {
                const auto& points = path.CPoints();

                if( simple )
                    continue;

                if( std::adjacent_find( points.begin(), points.end() ) == points.end() )
                {
                    // The graph only inserts the first self-contact when it
                    // differs from the endpoint. If the split is a no-op,
                    // every vertex still has just its path neighbours.
                    auto contact = path.SelfIntersecting();
                    simple = !contact || contact->p == path.CLastPoint();

                    if( !simple )
                    {
                        SHAPE_LINE_CHAIN split( path );
                        split.Split( contact->p );
                        simple = split.CPoints() == points;
                    }

                    if( simple )
                        continue;
                }
            }

            bool stat = aLine.Walkaround( *hullPtr, walkedPath, aCw );

            PNS_DBG( Dbg(), AddShape, hullPtr, YELLOW, 10000, wxString::Format( "hull stat %d", stat?1:0 ) );
            PNS_DBG( Dbg(), AddShape, &walkedPath, RED, 10000, wxString::Format( "walk stat %d", stat?1:0 ) );
            PNS_DBG( Dbg(), AddItem, clItem, WHITE, 10000, wxString::Format( "item stat %d", stat?1:0 ) );

            if( !stat )
            {
                PNS_DBGN( Dbg(), EndGroup );
                return false;
            }

            aLine.SetShape( walkedPath );
            simple = false;
            simplified = false;
        }

        if( !input.empty() )
            aCache.walks.push_back( { aCw, aCluster.m_items, std::move( input ), aLine.CLine() } );

        PNS_DBGN( Dbg(), EndGroup );

        return true;
    };

    if( m_enabledPolicies[WP_CW] && m_currentResult.status[WP_CW] == ST_IN_PROGRESS )
    {
        bool stat = processCluster( pendingClusters[ WP_CW ], m_currentResult.lines[ WP_CW ], true );
        if( !stat )
            m_currentResult.status[ WP_CW ] = ST_STUCK;
    }

    if( m_enabledPolicies[WP_CCW] && m_currentResult.status[WP_CCW] == ST_IN_PROGRESS )
    {
        bool stat = processCluster( pendingClusters[ WP_CCW ], m_currentResult.lines[ WP_CCW ], false );
        if( !stat )
            m_currentResult.status[ WP_CCW ] = ST_STUCK;
    }

    if( m_enabledPolicies[WP_SHORTEST] && m_currentResult.status[WP_SHORTEST] == ST_IN_PROGRESS )
    {
        LINE& line = m_currentResult.lines[WP_SHORTEST];
        LINE  path_cw( line ), path_ccw( line );

        auto st_cw = processCluster( pendingClusters[WP_SHORTEST], path_cw, true );
        auto st_ccw = processCluster( pendingClusters[WP_SHORTEST], path_ccw, false );

        opts.m_filter = m_collisionFilter;

        bool cw_coll = st_cw ? m_world->CheckColliding( &path_cw, opts ).has_value() : false;
        bool ccw_coll = st_ccw ? m_world->CheckColliding( &path_ccw, opts ).has_value() : false;

        double lengthFactorCw = (double) path_cw.CLine().Length() / (double) m_initialLength;
        double lengthFactorCcw = (double) path_ccw.CLine().Length() / (double) m_initialLength;

        PNS_DBG( Dbg(), AddItem, &path_cw, RED, 10000, wxString::Format( "shortest-cw stat %d lf %.1f", st_cw?1:0, lengthFactorCw ) );
        PNS_DBG( Dbg(), AddItem, &path_ccw, BLUE, 10000, wxString::Format( "shortest-ccw stat %d lf %.1f", st_ccw?1:0, lengthFactorCcw ) );


        std::optional<LINE> shortest;
        std::optional<LINE> shortest_alt;


        if( st_cw && st_ccw )
        {
            if( ( !cw_coll && !ccw_coll ) || ( cw_coll && ccw_coll ) )
            {
                if( path_cw.CLine().Length() > path_ccw.CLine().Length() )
                {
                    shortest = path_ccw;
                    shortest_alt = path_cw;
                }
                else
                {
                    shortest = path_cw;
                    shortest_alt = path_ccw;
                }
            }
            else if( !cw_coll )
                shortest = path_cw;
            else if( !ccw_coll )
                shortest = path_ccw;

        }
        else if( st_ccw )
            shortest = path_ccw;
        else if( st_cw )
            shortest = path_cw;

        bool anyColliding = false;

        if( shortest.has_value() )
        {
            PNS_DBG( Dbg(), AddItem, &shortest.value(), RED, 10000, wxString::Format( "shortest-l" ) );

            for( auto& item : m_processedItems )
            {
                std::set<PNS::OBSTACLE> obstacles;
                PNS::COLLISION_SEARCH_CONTEXT ctx( obstacles, opts );
                if( shortest->Collide( item, m_world, shortest->Layer(), &ctx ) )
                {
                    anyColliding = true;
                    break;
                }
            }

            PNS_DBG( Dbg(), Message, wxString::Format("check-back cc %d items %d coll %d", (int) pendingClusters[ WP_SHORTEST ].m_items.size(), (int) m_processedItems.size(), anyColliding ? 1: 0 ) );
        }

        if ( anyColliding )
        {
            shortest = std::move( shortest_alt );
        }

        if( !shortest )
        {
            m_currentResult.status[WP_SHORTEST] = ST_STUCK;
        }
        else
        {
            m_currentResult.lines[WP_SHORTEST] = *shortest;
        }

        for( auto item : pendingClusters[ WP_SHORTEST ].m_items )
            m_processedItems.insert( item );
    }

    return ST_IN_PROGRESS;
}


const WALKAROUND::RESULT WALKAROUND::Route( const LINE& aInitialPath )
{
    RESULT result;

    m_initialLength = aInitialPath.CLine().Length();

    // special case for via-in-the-middle-of-track placement

#if 0
    if( aInitialPath.PointCount() <= 1 )
    {
        if( aInitialPath.EndsWithVia() && m_world->CheckColliding( &aInitialPath.Via(),
                                                                   m_itemMask ) )
            {
                // fixme restult
            }
            //return RESULT( STUCK, STUCK );

        return RESULT(); //( DONE, DONE, aInitialPath, aInitialPath );
    }
#endif

    ROUTE_CACHE cache;
    start( aInitialPath );

    m_processedItems.clear();
    m_overflowObstacles.clear();

    PNS_DBG( Dbg(), AddItem, &aInitialPath, WHITE, 10000, wxT( "initial-path" ) );

    while( m_iteration < m_iterationLimit )
    {
        if( m_timeLimit && m_timeLimit->Expired() )
        {
            for( int pol = 0; pol < MaxWalkPolicies; pol++ )
            {
                if( m_enabledPolicies[pol] && m_currentResult.status[pol] == ST_IN_PROGRESS )
                    m_currentResult.status[pol] = ST_STUCK;
            }

            break;
        }

        bool finished = false;
        singleStep( cache );

        bool stillInProgress = false;

        for( int pol = 0; pol < MaxWalkPolicies; pol++ )
        {
            if (!m_enabledPolicies[pol])
                continue;

            auto& st = m_currentResult.status[pol];
            auto& ln = m_currentResult.lines[pol];

            if ( st == ST_DONE && m_anyCompletePolicyIsSuccess )
            {
                finished = true;
                break;
            }

            double lengthFactor = (double) ln.CLine().Length() / (double) aInitialPath.CLine().Length();
            // In some situations, there isn't a trivial path (or even a path at all).  Hitting the
            // iteration limit causes lag, so we can exit out early if the walkaround path gets very long
            // compared with the initial path.  If the length exceeds the initial length times this factor,
            // fail out.
            if( m_lengthLimitOn )
            {
                if( st != ST_DONE && lengthFactor > m_lengthExpansionFactor )
                    st = ST_ALMOST_DONE;
            }

            PNS_DBG( Dbg(), Message, wxString::Format( "check-wp iter %d st %d i %d lf %.1f", m_iteration, st, pol, lengthFactor ) );

            if ( st == ST_IN_PROGRESS )
                stillInProgress = true;
        }

        if( !stillInProgress || finished )
            break;

        m_iteration++;
    }


    for( int pol = 0; pol < MaxWalkPolicies; pol++ )
    {
        auto&       st = m_currentResult.status[pol];
        const auto& ln = m_currentResult.lines[pol].CLine();

        m_currentResult.lines[pol].ClearLinks();
        if( st == ST_IN_PROGRESS )
            st = ST_ALMOST_DONE;

        if( ln.SegmentCount() < 1 || ln.CPoint( 0 ) != aInitialPath.CPoint( 0 ) )
        {
            st = ST_STUCK;
        }

        if( ln.PointCount() > 0 && ln.CLastPoint() != aInitialPath.CLastPoint() )
        {
            st = ST_ALMOST_DONE;

        }
        PNS_DBG( Dbg(), Message, wxString::Format( "stat=%d", st ) );

    }


    return m_currentResult;
}

void WALKAROUND::SetAllowedPolicies( std::vector<WALK_POLICY> aPolicies, bool aAnyCompletePolicyIsSuccess )
{
    for( int i = 0; i < MaxWalkPolicies; i++ )
        m_enabledPolicies[i] =  false;

    for ( auto p : aPolicies )
        m_enabledPolicies[p] = true;
    
    m_anyCompletePolicyIsSuccess = aAnyCompletePolicyIsSuccess;
}

void WALKAROUND::SetClearanceOverride( CLEARANCE_OVERRIDE_FUNC aFunc )
{
    m_overrideClearance = aFunc;
}


}

