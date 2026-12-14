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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "optimize_tracks_board.h"

#include <algorithm>
#include <memory>
#include <set>

#include <board.h>
#include <board_design_settings.h>
#include <commit.h>
#include <drc/drc_engine.h>
#include <netinfo.h>
#include <pcb_track.h>

#include <wx/filename.h>

#include "pns_kicad_iface.h"
#include "pns_line.h"
#include "pns_node.h"
#include "pns_optimizer.h"
#include "pns_router.h"
#include "pns_routing_settings.h"
#include "pns_segment.h"


namespace
{

/**
 * The router's board interface without an editor: what the router commits goes to a COMMIT
 * (the editor's PNS_KICAD_IFACE does the same through its tool's BOARD_COMMIT).
 */
class COMMIT_IFACE : public PNS_KICAD_IFACE_BASE
{
public:
    COMMIT_IFACE( COMMIT* aCommit, OPTIMIZE_TRACKS_RESULT& aResult ) :
            m_commit( aCommit ),
            m_result( aResult )
    {}

    ~COMMIT_IFACE() override
    {
        // Tracks made and then replaced again in the same run were dropped from the commit
        for( BOARD_ITEM* item : m_orphans )
            delete item;
    }

    void RemoveItem( PNS::ITEM* aItem ) override
    {
        BOARD_ITEM* parent = aItem->Parent();

        if( !parent || !parent->IsType( { PCB_TRACE_T, PCB_ARC_T } ) )
            return;

        if( m_created.erase( parent ) )
        {
            // One of ours: dropping it from the commit cancels its add, and we still own it
            std::erase( m_result.m_added, parent );
            m_orphans.push_back( parent );
        }
        else
        {
            m_result.m_removed.push_back( parent );
        }

        m_commit->Remove( parent );
    }

    void AddItem( PNS::ITEM* aItem ) override
    {
        BOARD_CONNECTED_ITEM* boardItem = nullptr;
        NETINFO_ITEM*         net = static_cast<NETINFO_ITEM*>( aItem->Net() );

        if( !net )
            net = NETINFO_LIST::OrphanedItem();

        switch( aItem->Kind() )
        {
        case PNS::ITEM::SEGMENT_T:
        {
            PNS::SEGMENT* seg = static_cast<PNS::SEGMENT*>( aItem );
            PCB_TRACK*    track = new PCB_TRACK( m_board );

            track->SetStart( seg->Seg().A );
            track->SetEnd( seg->Seg().B );
            track->SetWidth( seg->Width() );
            track->SetLayer( GetBoardLayerFromPNSLayer( seg->Layers().Start() ) );
            track->SetNet( net );

            if( BOARD_ITEM* source = aItem->GetSourceItem();
                source && source->IsType( { PCB_TRACE_T, PCB_ARC_T } ) )
            {
                PCB_TRACK* sourceTrack = static_cast<PCB_TRACK*>( source );
                track->SetHasSolderMask( sourceTrack->HasSolderMask() );
                track->SetLocalSolderMaskMargin( sourceTrack->GetLocalSolderMaskMargin() );
            }

            boardItem = track;
            break;
        }

        default:
            // Lines with arcs are skipped and the optimizer adds no vias
            break;
        }

        if( !boardItem )
            return;

        aItem->SetParent( boardItem );
        m_created.insert( boardItem );
        m_result.m_added.push_back( boardItem );
        m_commit->Add( boardItem );
    }

    void UpdateItem( PNS::ITEM* aItem ) override
    {
        // The optimized lines' segments are new, never updated versions of the old ones
    }

private:
    COMMIT*                 m_commit;
    OPTIMIZE_TRACKS_RESULT& m_result;
    std::set<BOARD_ITEM*>   m_created;
    std::vector<BOARD_ITEM*> m_orphans;
};


/// The router takes clearances from the board's DRC engine, which a board loaded without an
/// editor doesn't have yet (as RouteSketchOnBoard does).
void ensureDrcEngine( BOARD* aBoard )
{
    BOARD_DESIGN_SETTINGS& bds = aBoard->GetDesignSettings();

    if( !bds.m_DRCEngine )
    {
        bds.m_DRCEngine = std::make_shared<DRC_ENGINE>( aBoard, &bds );
    }
    else
    {
        // Net classes and rules may have changed since the engine was built
        aBoard->SynchronizeNetsAndNetClasses( false );
    }

    try
    {
        bds.m_DRCEngine->InitEngine( wxFileName( aBoard->GetDesignRulesPath() ) );
    }
    catch( ... )
    {
        // Custom rules that fail to compile only matter to DRC; the implicit constraints from
        // the board setup still apply
    }
}

} // namespace


OPTIMIZE_TRACKS_RESULT OptimizeTracksOnBoard( BOARD* aBoard,
                                              const std::vector<BOARD_CONNECTED_ITEM*>& aTracks,
                                              COMMIT* aCommit, bool aRestrictAngles )
{
    OPTIMIZE_TRACKS_RESULT result;

    if( !aBoard || !aCommit )
        return result;

    std::vector<BOARD_CONNECTED_ITEM*> tracks;

    for( BOARD_CONNECTED_ITEM* item : aTracks )
    {
        if( item && item->IsType( { PCB_TRACE_T, PCB_ARC_T } )
            && std::find( tracks.begin(), tracks.end(), item ) == tracks.end() )
        {
            tracks.push_back( item );
        }
    }

    if( tracks.empty() )
        return result;

    ensureDrcEngine( aBoard );

    PNS::ROUTER           router;
    COMMIT_IFACE          iface( aCommit, result );
    PNS::ROUTING_SETTINGS settings( nullptr, "" );

    iface.SetBoard( aBoard );
    router.SetInterface( &iface );
    router.ClearWorld();
    router.SyncWorld();
    router.LoadSettings( &settings );

    PNS::NODE*          world = router.GetWorld();
    PNS::RULE_RESOLVER* rules = world->GetRuleResolver();

    // Every segment of a line already seen: a line is considered once however many of its
    // tracks were asked for
    std::set<const BOARD_ITEM*> seen;

    int effort = PNS::OPTIMIZER::MERGE_SEGMENTS
                 | PNS::OPTIMIZER::MERGE_OBTUSE
                 | PNS::OPTIMIZER::MERGE_COLINEAR
                 | PNS::OPTIMIZER::SMART_PADS
                 | PNS::OPTIMIZER::FANOUT_CLEANUP;

    if( aRestrictAngles )
        effort |= PNS::OPTIMIZER::REQUIRE_OBTUSE_ANGLES;

    for( BOARD_CONNECTED_ITEM* track : tracks )
    {
        // Gone when an earlier line took it with it
        PNS::ITEM* pnsItem = world->FindItemByParent( track );

        if( seen.count( track ) || !pnsItem
            || !pnsItem->OfKind( PNS::ITEM::SEGMENT_T | PNS::ITEM::ARC_T ) )
        {
            continue;
        }

        PNS::LINE originalLine = world->AssembleLine( static_cast<PNS::LINKED_ITEM*>( pnsItem ) );

        for( const PNS::LINKED_ITEM* link : originalLine.Links() )
        {
            if( link->Parent() )
                seen.insert( link->Parent() );
        }

        seen.insert( track );
        result.m_considered++;

        // Differential pairs can't be optimized as individual lines
        if( rules && rules->DpCoupledNet( track->GetNet() ) )
        {
            result.m_skipped++;
            result.m_skippedDiffPair++;
            continue;
        }

        // Locked copper stays as its designer left it (the editor's optimizer would move it)
        if( std::any_of( originalLine.Links().begin(), originalLine.Links().end(),
                         []( const PNS::LINKED_ITEM* aLink )
                         {
                             return aLink->Parent() && aLink->Parent()->IsLocked();
                         } ) )
        {
            result.m_skipped++;
            result.m_skippedLocked++;
            continue;
        }

        // Not until the optimizer is arc-aware
        if( originalLine.ArcCount() > 0 )
        {
            result.m_skipped++;
            result.m_skippedArcs++;
            continue;
        }

        std::unique_ptr<PNS::NODE> branch( world->Branch() );
        branch->Remove( originalLine );

        PNS::LINE optimizedLine( originalLine );
        optimizedLine.ClearLinks();

        bool optimized = PNS::OPTIMIZER::Optimize( &optimizedLine, effort, branch.get() );

        if( !optimized || optimizedLine.CompareGeometry( originalLine ) )
            continue;

        if( branch->CheckColliding( &optimizedLine ) )
            continue;

        branch->Add( optimizedLine );

        // Hands the branch's changes to the interface (and so to the commit) and the world
        router.CommitRouting( branch.release() );
        result.m_optimized++;
    }

    return result;
}
