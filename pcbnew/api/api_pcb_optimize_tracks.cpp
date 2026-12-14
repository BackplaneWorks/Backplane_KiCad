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

#include <optional>
#include <vector>

#include <api/api_handler_pcb.h>
#include <board.h>
#include <board_commit.h>
#include <pcb_edit_frame.h>
#include <pcb_track.h>
#include <router/optimize_tracks_board.h>
#include <tool/tool_manager.h>
#include <tools/pcb_selection_tool.h>

using namespace kiapi::common::commands;
using namespace kiapi::backplane;


HANDLER_RESULT<OptimizeTracksResponse> API_HANDLER_PCB::handleOptimizeTracks(
        const HANDLER_CONTEXT<OptimizeTracks>& aCtx )
{
    auto badRequest =
            []( const std::string& aMessage )
            {
                ApiResponseStatus e;
                e.set_status( ApiStatusCode::AS_BAD_REQUEST );
                e.set_error_message( aMessage );
                return tl::unexpected( e );
            };

    if( !aCtx.Request.has_board() )
        return badRequest( "OptimizeTracks needs `board` (the board's DocumentSpecifier)" );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    std::vector<BOARD_CONNECTED_ITEM*> tracks;

    auto addTrack =
            [&]( EDA_ITEM* aItem )
            {
                if( aItem && aItem->IsType( { PCB_TRACE_T, PCB_ARC_T } ) )
                    tracks.push_back( static_cast<BOARD_CONNECTED_ITEM*>( aItem ) );
            };

    if( aCtx.Request.items_size() > 0 )
    {
        for( const kiapi::common::types::KIID& id : aCtx.Request.items() )
        {
            std::optional<BOARD_ITEM*> item = getItemById( KIID( id.value() ) );

            if( !item )
                return badRequest( fmt::format( "item {} is not on the board", id.value() ) );

            addTrack( *item );
        }
    }
    else if( frame() )
    {
        if( PCB_SELECTION_TOOL* selectionTool = toolManager()->GetTool<PCB_SELECTION_TOOL>() )
        {
            for( EDA_ITEM* item : selectionTool->GetSelection().GetItemsSortedBySelectionOrder() )
                addTrack( item );
        }
    }
    else
    {
        // A headless server keeps the selection on the items themselves
        for( PCB_TRACK* track : board()->Tracks() )
        {
            if( track->IsSelected() )
                addTrack( track );
        }
    }

    OptimizeTracksResponse response;

    if( tracks.empty() )
        return response;

    // Join the client's open commit if it has one, so the changes go with the rest of it
    COMMIT*                commit = getCurrentCommit( aCtx.ClientName );
    OPTIMIZE_TRACKS_RESULT result = OptimizeTracksOnBoard( board(), tracks, commit,
                                                           aCtx.Request.require_obtuse_angles() );

    response.set_considered( result.m_considered );
    response.set_optimized( result.m_optimized );
    response.set_skipped( result.m_skipped );
    response.set_skipped_diff_pair( result.m_skippedDiffPair );
    response.set_skipped_arcs( result.m_skippedArcs );
    response.set_skipped_locked( result.m_skippedLocked );

    for( BOARD_ITEM* item : result.m_added )
        response.add_changed()->set_value( item->m_Uuid.AsStdString() );

    for( BOARD_ITEM* item : result.m_removed )
        response.add_removed()->set_value( item->m_Uuid.AsStdString() );

    if( !m_activeClients.count( aCtx.ClientName ) )
    {
        if( result.m_optimized > 0 )
        {
            pushCurrentCommit( aCtx.ClientName, _( "Optimize tracks via API" ) );
        }
        else
        {
            // Nothing staged: drop the empty commit rather than push an empty undo step
            m_commits.erase( aCtx.ClientName );
        }
    }

    return response;
}
