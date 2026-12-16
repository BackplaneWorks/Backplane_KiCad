
/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright (C) 2023 Jon Evans <jon@craftyjon.com>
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

#include <set>
#include <fmt/ranges.h>
#include <magic_enum.hpp>

#include <wx/dir.h>
#include <wx/filename.h>

#include <common.h>
#include <api/api_handler_board.h>
#include <api/api_pcb_utils.h>
#include <api/api_enums.h>
#include <api/api_utils.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <footprint.h>
#include <footprint_library_adapter.h>
#include <kicad_clipboard.h>
#include <libraries/library_manager.h>
#include <pad.h>
#include <pcb_base_edit_frame.h>
#include <pcb_field.h>
#include <pcb_group.h>
#include <pcb_io/pcb_io_mgr.h>
#include <project_pcb.h>
#include <wildcards_and_files_ext.h>
#include <tools/generator_tool.h>
#include <pcb_track.h>
#include <board_tables/generated_table_refresh.h>
#include <pcb_generated_table.h>
#include <pcb_table.h>
#include <pcb_tablecell.h>
#include <pcb_3d_body.h>

#include <layer_ids.h>
#include <project.h>
#include <tool/common_tools.h>
#include <tool/action_manager.h>
#include <tool/tool_manager.h>
#include <tools/pcb_actions.h>
#include <tools/pcb_selection_tool.h>
#include <widgets/appearance_controls.h>
#include <widgets/mdw_member_index.h>

#include <api/common/types/base_types.pb.h>

using namespace kiapi::common::commands;
using types::CommandStatus;

using types::DocumentType;
using types::ItemRequestStatus;


API_HANDLER_BOARD::API_HANDLER_BOARD( std::shared_ptr<BOARD_CONTEXT> aContext,
                                      EDA_BASE_FRAME* aFrame ) :
        API_HANDLER_EDITOR( aFrame ),
        m_context( std::move( aContext ) )
{
    wxCHECK( m_context, /* void */ );

    registerHandler<RunAction, RunActionResponse>( &API_HANDLER_BOARD::handleRunAction );

    registerHandler<GetItemsById, GetItemsResponse>( &API_HANDLER_BOARD::handleGetItemsById );

    registerHandler<GetSelection, SelectionResponse>( &API_HANDLER_BOARD::handleGetSelection );
    registerHandler<ClearSelection, Empty>( &API_HANDLER_BOARD::handleClearSelection );
    registerHandler<AddToSelection, SelectionResponse>( &API_HANDLER_BOARD::handleAddToSelection );
    registerHandler<RemoveFromSelection, SelectionResponse>(
            &API_HANDLER_BOARD::handleRemoveFromSelection );
    registerHandler<FocusOnItems, Empty>( &API_HANDLER_BOARD::handleFocusOnItems );

    registerHandler<GetBoardStackup, BoardStackupResponse>( &API_HANDLER_BOARD::handleGetStackup );
    registerHandler<GetBoardEnabledLayers, BoardEnabledLayersResponse>(
        &API_HANDLER_BOARD::handleGetBoardEnabledLayers );
    registerHandler<GetGraphicsDefaults, GraphicsDefaultsResponse>(
            &API_HANDLER_BOARD::handleGetGraphicsDefaults );
    registerHandler<GetBoundingBox, GetBoundingBoxResponse>( &API_HANDLER_BOARD::handleGetBoundingBox );
    registerHandler<GetBoardBoundingBox, BoardBoundingBoxResponse>(
            &API_HANDLER_BOARD::handleGetBoardBoundingBox );
    registerHandler<GetPadShapeAsPolygon, PadShapeAsPolygonResponse>(
            &API_HANDLER_BOARD::handleGetPadShapeAsPolygon );
    registerHandler<CheckPadstackPresenceOnLayers, PadstackPresenceResponse>(
            &API_HANDLER_BOARD::handleCheckPadstackPresenceOnLayers );
    registerHandler<ExpandTextVariables, ExpandTextVariablesResponse>(
            &API_HANDLER_BOARD::handleExpandTextVariables );

    registerHandler<InteractiveMoveItems, Empty>( &API_HANDLER_BOARD::handleInteractiveMoveItems );
    registerHandler<FlipItems, FlipItemsResponse>( &API_HANDLER_BOARD::handleFlipItems );

    registerHandler<SaveDocumentToString, SavedDocumentResponse>(
            &API_HANDLER_BOARD::handleSaveDocumentToString );
    registerHandler<SaveSelectionToString, SavedSelectionResponse>(
            &API_HANDLER_BOARD::handleSaveSelectionToString );
    registerHandler<ParseAndCreateItemsFromString, CreateItemsResponse>(
            &API_HANDLER_BOARD::handleParseAndCreateItemsFromString );
    registerHandler<GetVisibleLayers, BoardLayers>( &API_HANDLER_BOARD::handleGetVisibleLayers );
    registerHandler<SetVisibleLayers, Empty>( &API_HANDLER_BOARD::handleSetVisibleLayers );
    registerHandler<GetActiveLayer, BoardLayerResponse>( &API_HANDLER_BOARD::handleGetActiveLayer );
    registerHandler<SetActiveLayer, Empty>( &API_HANDLER_BOARD::handleSetActiveLayer );
    registerHandler<kiapi::backplane::SaveFootprintToLibrary,
                    kiapi::backplane::SaveFootprintToLibraryResponse>(
            &API_HANDLER_BOARD::handleSaveFootprintToLibrary );
}


std::optional<ApiResponseStatus> API_HANDLER_BOARD::checkForHeadless(
        const std::string& aCommandName ) const
{
    if( m_frame )
        return std::nullopt;

    ApiResponseStatus e;
    e.set_status( ApiStatusCode::AS_UNIMPLEMENTED );
    e.set_error_message( fmt::format( "{} is not available in headless mode", aCommandName ) );
    return e;
}


BOARD_ITEM_CONTAINER* API_HANDLER_BOARD::getDefaultContainer()
{
    return board();
}


wxString API_HANDLER_BOARD::describeItem( EDA_ITEM* aItem ) const
{
    if( FOOTPRINT* fp = dynamic_cast<FOOTPRINT*>( aItem ) )
        return fp->GetReference();

    if( BOARD_CONNECTED_ITEM* ci = dynamic_cast<BOARD_CONNECTED_ITEM*>( aItem ) )
    {
        if( FOOTPRINT* parent = ci->GetParentFootprint() )
            return parent->GetReference() + wxS( " " ) + aItem->GetFriendlyName();

        return wxString::Format( _( "%s on %s (%s)" ), aItem->GetFriendlyName(),
                                 ci->GetLayerName(), ci->GetNetname() );
    }

    return API_HANDLER_EDITOR::describeItem( aItem );
}


EDA_ITEM* API_HANDLER_BOARD::resolveLiveItem( const KIID& aId )
{
    BOARD* board = this->board();
    return board ? board->ResolveItem( aId, true ) : nullptr;
}


void API_HANDLER_BOARD::pushCurrentCommit( const std::string& aClientName,
                                            const wxString& aMessage )
{
    // A request whose every item was refused leaves an empty commit, which must not dirty the board
    auto       it = m_commits.find( aClientName );
    const bool changed = it != m_commits.end() && !it->second.second->Empty();

    // Nets and the board itself feed the layer box, the appearance and net panels; plain items
    // do not, and rebuilding those panels after every edit relayouts the whole frame
    bool structural = false;

    if( changed )
    {
        for( const auto& [item, type] : it->second.second->StagedItems() )
        {
            if( item && ( item->Type() == PCB_NETINFO_T || item->Type() == PCB_T ) )
                structural = true;
        }
    }

    API_HANDLER_EDITOR::pushCurrentCommit( aClientName, aMessage );

    if( changed && structural )
        onModified();
    else if( changed )
        onItemsCommitted();
}


std::unique_ptr<COMMIT> API_HANDLER_BOARD::createCommit()
{
    if( m_frame )
        return std::make_unique<BOARD_COMMIT>( static_cast<EDA_DRAW_FRAME*>( m_frame ) );

    bool isFootprintEditor = thisDocumentType() == kiapi::common::types::DOCTYPE_FOOTPRINT;

    return std::make_unique<BOARD_COMMIT>( toolManager(), !isFootprintEditor, isFootprintEditor );
}


std::optional<BOARD_ITEM*> API_HANDLER_BOARD::getItemById( const KIID& aId ) const
{
    BOARD_ITEM* item = board()->ResolveItem( aId, true );

    if( !item )
        return std::nullopt;

    return item;
}


HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>> API_HANDLER_BOARD::createItemForType( KICAD_T aType,
        BOARD_ITEM_CONTAINER* aContainer )
{
    if( !aContainer )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( "Tried to create an item in a null container" );
        return tl::unexpected( e );
    }

    if( aType == PCB_PAD_T && !dynamic_cast<FOOTPRINT*>( aContainer ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( fmt::format( "Tried to create a pad in {}, which is not a footprint",
                                          aContainer->GetFriendlyName().ToStdString() ) );
        return tl::unexpected( e );
    }
    else if( aType == PCB_FOOTPRINT_T && !dynamic_cast<BOARD*>( aContainer ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( fmt::format( "Tried to create a footprint in {}, which is not a board",
                                          aContainer->GetFriendlyName().ToStdString() ) );
        return tl::unexpected( e );
    }

    if( dynamic_cast<FOOTPRINT*>( aContainer ) )
    {
        static const std::set<KICAD_T> s_footprintItemTypes = {
            PCB_FIELD_T, PCB_BARCODE_T, PCB_TEXT_T, PCB_TEXTBOX_T, PCB_SHAPE_T,
            PCB_REFERENCE_IMAGE_T, PCB_TABLE_T, PCB_PAD_T, PCB_ZONE_T, PCB_GROUP_T,
            PCB_CONSTRAINT_T, PCB_POINT_T, PCB_DIM_ALIGNED_T, PCB_DIM_LEADER_T,
            PCB_DIM_CENTER_T, PCB_DIM_RADIAL_T, PCB_DIM_ORTHOGONAL_T, PCB_3D_BODY_T
        };

        if( !s_footprintItemTypes.contains( aType ) )
        {
            ApiResponseStatus e;
            e.set_status( ApiStatusCode::AS_BAD_REQUEST );
            e.set_error_message( fmt::format( "items of type {} cannot be created in a footprint",
                                              magic_enum::enum_name( aType ) ) );
            return tl::unexpected( e );
        }
    }

    std::unique_ptr<BOARD_ITEM> created = CreateItemForType( aType, aContainer );

    if( !created )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( fmt::format( "Tried to create an item of type {}, which is unhandled",
                                          magic_enum::enum_name( aType ) ) );
        return tl::unexpected( e );
    }

    return created;
}


void API_HANDLER_BOARD::deleteItemsInternal( std::map<KIID, ItemDeletionStatus>& aItemsToDelete,
                                              const std::string& aClientName )
{
    BOARD* board = this->board();
    std::vector<BOARD_ITEM*> validatedItems;

    for( std::pair<const KIID, ItemDeletionStatus> pair : aItemsToDelete )
    {
        if( BOARD_ITEM* item = board->ResolveItem( pair.first, true ) )
        {
            // A footprint without its mandatory fields is not a state the editor can load or
            // render; the const field accessors return nullptr and callers dereference them
            if( item->Type() == PCB_FIELD_T && static_cast<PCB_FIELD*>( item )->IsMandatory() )
            {
                aItemsToDelete[pair.first] = ItemDeletionStatus::IDS_IMMUTABLE;
                continue;
            }

            // A generated table writes its own cells, so there is nothing a client could clear
            if( IsGeneratedTableCell( item ) )
            {
                aItemsToDelete[pair.first] = ItemDeletionStatus::IDS_IMMUTABLE;
                continue;
            }

            validatedItems.push_back( item );
            aItemsToDelete[pair.first] = ItemDeletionStatus::IDS_OK;
        }

        // Note: we don't currently support locking items from API modification, but here is where
        // to add it in the future (and return IDS_IMMUTABLE)
    }

    COMMIT* commit = getCurrentCommit( aClientName );

    for( BOARD_ITEM* item : validatedItems )
    {
        if( item->Type() == PCB_TABLECELL_T )
        {
            // Cells are owned by their table; the commit removal path doesn't handle them.
            // Match the GUI delete: clear the cell contents.
            commit->Modify( item );
            static_cast<PCB_TABLECELL*>( item )->SetText( wxEmptyString );
        }
        else if( item->Type() == PCB_GENERATOR_T )
        {
            TOOL_MANAGER* mgr = toolManager();

            if( ensureGeneratorTool() )
            {
                mgr->RunSynchronousAction<PCB_GENERATOR*>( PCB_ACTIONS::genRemove, commit,
                                                           static_cast<PCB_GENERATOR*>( item ) );
            }
            else
            {
                commit->Remove( item );
            }
        }
        else
        {
            commit->Remove( item );
        }
    }

    if( !m_activeClients.count( aClientName ) )
        pushCurrentCommit( aClientName, _( "Deleted items via API" ) );
}


GENERATOR_TOOL* API_HANDLER_BOARD::ensureGeneratorTool() const
{
    TOOL_MANAGER* mgr = toolManager();

    if( !mgr->FindTool( GENERATOR_TOOL_NAME ) )
    {
        mgr->RegisterTool( new GENERATOR_TOOL );
        mgr->ResetTools( TOOL_BASE::RUN );
    }

    return mgr->GetTool<GENERATOR_TOOL>();
}


void API_HANDLER_BOARD::regenerateGenerators( GENERATOR_TOOL* aTool, BOARD_COMMIT* aCommit,
                                              const std::vector<PCB_GENERATOR*>& aGenerators,
                                              std::function<void( const KIID&, ItemStatus )> aResultHandler ) const
{
    BOARD* board = this->board();

    for( PCB_GENERATOR* generator : aGenerators )
    {
        ItemStatus status;

        try
        {
            generator->EditStart( aTool, board, aCommit );
            bool ok = generator->Update( aTool, board, aCommit );
            generator->EditFinish( aTool, board, aCommit );

            status.set_code( ok ? ItemStatusCode::ISC_OK : ItemStatusCode::ISC_INVALID_DATA );

            if( !ok )
                status.set_error_message( "the generator reported an update failure" );
        }
        catch( const std::exception& exc )
        {
            status.set_code( ItemStatusCode::ISC_INVALID_DATA );
            status.set_error_message( fmt::format( "regeneration exception: {}", exc.what() ) );
        }

        if( aResultHandler )
            aResultHandler( generator->m_Uuid, status );
    }
}


std::optional<EDA_ITEM*> API_HANDLER_BOARD::getItemFromDocument(
        const DocumentSpecifier& aDocument, const KIID& aId )
{
    if( !validateDocument( aDocument ) )
        return std::nullopt;

    return getItemById( aId );
}


HANDLER_RESULT<ItemRequestStatus> API_HANDLER_BOARD::handleCreateUpdateItemsInternal( bool aCreate,
        const std::string& aClientName,
        const types::ItemHeader &aHeader,
        const google::protobuf::RepeatedPtrField<google::protobuf::Any>& aItems,
        std::function<void( ItemStatus, google::protobuf::Any )> aItemHandler )
{
    ApiResponseStatus e;

    auto containerResult = validateItemHeaderDocument( aHeader );

    if( !containerResult && containerResult.error().status() == ApiStatusCode::AS_UNHANDLED )
    {
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }
    else if( !containerResult )
    {
        e.CopyFrom( containerResult.error() );
        return tl::unexpected( e );
    }

    BOARD* board = this->board();
    BOARD_ITEM_CONTAINER* container = getDefaultContainer();

    if( containerResult->has_value() )
    {
        const KIID& containerId = **containerResult;
        std::optional<BOARD_ITEM*> optItem = getItemById( containerId );

        if( optItem )
        {
            container = dynamic_cast<BOARD_ITEM_CONTAINER*>( *optItem );

            if( !container )
            {
                e.set_status( ApiStatusCode::AS_BAD_REQUEST );
                e.set_error_message( fmt::format( "The requested container {} is not a valid board item container",
                                                  containerId.AsStdString() ) );
                return tl::unexpected( e );
            }
        }
        else
        {
            e.set_status( ApiStatusCode::AS_BAD_REQUEST );
            e.set_error_message( fmt::format( "The requested container {} does not exist in this document",
                                              containerId.AsStdString() ) );
            return tl::unexpected( e );
        }
    }

    BOARD_COMMIT* commit = static_cast<BOARD_COMMIT*>( getCurrentCommit( aClientName ) );
    int           commitCheckpoint = commit->Checkpoint();

    for( const google::protobuf::Any& anyItem : aItems )
    {
        ItemStatus status;
        std::optional<KICAD_T> type = TypeNameFromAny( anyItem );

        if( !type )
        {
            status.set_code( ItemStatusCode::ISC_INVALID_TYPE );
            status.set_error_message( fmt::format( "Could not decode a valid type from {}", anyItem.type_url() ) );
            aItemHandler( status, anyItem );
            continue;
        }

        if( type == PCB_DIMENSION_T )
        {
            board::types::Dimension dimension;

            if( !anyItem.UnpackTo( &dimension ) )
            {
                status.set_code( ItemStatusCode::ISC_INVALID_TYPE );
                status.set_error_message( "Failed to unpack dimension" );
                aItemHandler( status, anyItem );
                continue;
            }

            switch( dimension.dimension_style_case() )
            {
            case board::types::Dimension::kAligned:                type = PCB_DIM_ALIGNED_T;    break;
            case board::types::Dimension::kOrthogonal:             type = PCB_DIM_ORTHOGONAL_T; break;
            case board::types::Dimension::kRadial:                 type = PCB_DIM_RADIAL_T;     break;
            case board::types::Dimension::kLeader:                 type = PCB_DIM_LEADER_T;     break;
            case board::types::Dimension::kCenter:                 type = PCB_DIM_CENTER_T;     break;
            case board::types::Dimension::DIMENSION_STYLE_NOT_SET:                              break;
            }
        }

        if( *type == PCB_SHAPE_T )
        {
            board::types::BoardGraphicShape shape;

            if(! anyItem.UnpackTo( &shape ) )
            {
                status.set_code( ItemStatusCode::ISC_INVALID_TYPE );
                status.set_error_message( "Failed to unpack shape" );
                aItemHandler( status, anyItem );
                continue;
            }

            if( shape.has_pad_custom_shape_options() )
            {
                status.set_code( ItemStatusCode::ISC_INVALID_DATA );
                status.set_error_message( "pad_custom_shape_options are only valid on shapes inside a pad's "
                                          "padstack custom shapes" );
                aItemHandler( status, anyItem );
                continue;
            }
        }

        HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>> creationResult =
                [&]() -> HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>>
                {
                    if( *type == PCB_GENERATOR_T )
                    {
                        std::optional<wxString> generatorType = GeneratorTypeFromAny( anyItem );

                        if( !generatorType )
                        {
                            ItemStatus genStatus;
                            genStatus.set_code( ItemStatusCode::ISC_INVALID_TYPE );
                            genStatus.set_error_message( fmt::format( "could not decode a generator from {}",
                                                                      anyItem.type_url() ) );
                            aItemHandler( genStatus, anyItem );
                            return HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>>( std::unique_ptr<BOARD_ITEM>() );
                        }

                        std::unique_ptr<BOARD_ITEM> genItem = CreateGeneratorForType( *generatorType, container );

                        if( !genItem )
                        {
                            ItemStatus genStatus;
                            genStatus.set_code( ItemStatusCode::ISC_INVALID_TYPE );
                            genStatus.set_error_message( fmt::format( "generator type {} is not registered",
                                                                      generatorType->ToStdString() ) );
                            aItemHandler( genStatus, anyItem );
                            return HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>>( std::unique_ptr<BOARD_ITEM>() );
                        }

                        return HANDLER_RESULT<std::unique_ptr<BOARD_ITEM>>( std::move( genItem ) );
                    }

                    return createItemForType( *type, container );
                }();

        if( !creationResult || !creationResult.value() )
        {
            if( !creationResult )
            {
                status.set_code( ItemStatusCode::ISC_INVALID_TYPE );
                status.set_error_message( creationResult.error().error_message() );
                aItemHandler( status, anyItem );
            }

            continue;
        }

        std::unique_ptr<BOARD_ITEM> item( std::move( *creationResult ) );

        bool unpacked = false;

        if( item->Type() == PCB_GENERATOR_T )
            unpacked = item->Deserialize( anyItem );
        else if( PCB_GROUP* group = dynamic_cast<PCB_GROUP*>( item.get() ) )
            unpacked = group->DeserializeGroup( anyItem, commit );
        else
            unpacked = item->Deserialize( anyItem );

        if( !unpacked )
        {
            commit->RevertToCheckpoint( commitCheckpoint );

            e.set_status( ApiStatusCode::AS_BAD_REQUEST );
            e.set_error_message( fmt::format( "could not unpack {} from request",
                                              item->GetClass().ToStdString() ) );
            return tl::unexpected( e );
        }

        // The message's cells were written under its old metadata, so they must be regenerated to match the new.
        // An update only carries settings, which are applied to the live table below
        if( aCreate && IsGeneratedTableType( item->Type() ) )
            static_cast<PCB_GENERATED_TABLE*>( item.get() )->RebuildCells( *board );

        if( std::vector<wxString> removed = item->RemoveConflictingCustomProperties(); !removed.empty() )
        {
            auto as_str =
                    []( const wxString& aIn )
                    {
                        return std::string( aIn.ToUTF8() );
                    };

            status.set_code( ItemStatusCode::ISC_INVALID_DATA );
            status.set_error_message( fmt::format( "Invalid custom properties for item {}: property name(s) '{}' "
                                                   "already in use",
                                                   item->m_Uuid.AsStdString(),
                                                   fmt::join( std::views::transform( removed, as_str ), ", " ) ) );

            aItemHandler( status, anyItem );
            continue;
        }

        std::optional<BOARD_ITEM*> optItem = getItemById( item->m_Uuid );

        if( aCreate && optItem )
        {
            status.set_code( ItemStatusCode::ISC_EXISTING );
            status.set_error_message( fmt::format( "an item with UUID {} already exists",
                                                   item->m_Uuid.AsStdString() ) );
            aItemHandler( status, anyItem );
            continue;
        }
        else if( !aCreate && !optItem )
        {
            status.set_code( ItemStatusCode::ISC_NONEXISTENT );
            status.set_error_message( fmt::format( "an item with UUID {} does not exist",
                                                   item->m_Uuid.AsStdString() ) );
            aItemHandler( status, anyItem );
            continue;
        }

        if( !aCreate && ( *optItem )->Type() != item->Type() )
        {
            status.set_code( ItemStatusCode::ISC_INVALID_TYPE );
            status.set_error_message( fmt::format( "item {} is of type {}, not {}",
                                                   item->m_Uuid.AsStdString(),
                                                   magic_enum::enum_name( ( *optItem )->Type() ),
                                                   magic_enum::enum_name( item->Type() ) ) );
            aItemHandler( status, anyItem );
            continue;
        }

        if( !aCreate && ( *optItem )->Type() == PCB_FOOTPRINT_T )
        {
            // Deserialize footprint updates onto the existing item so fields omitted from a
            // partial FootprintInstance, such as the definition, can retain their current data.
            std::unique_ptr<BOARD_ITEM> updated(
                    static_cast<BOARD_ITEM*>( ( *optItem )->Clone() ) );

            if( !updated->Deserialize( anyItem ) )
            {
                commit->RevertToCheckpoint( commitCheckpoint );

                e.set_status( ApiStatusCode::AS_BAD_REQUEST );
                e.set_error_message( fmt::format( "could not unpack {} from request",
                                                  updated->GetClass().ToStdString() ) );
                return tl::unexpected( e );
            }

            item = std::move( updated );
        }

        // A generated table rewrites its cells from the board, and a new cell would be a row with no key
        if( item->Type() == PCB_TABLECELL_T
            && ( aCreate ? IsGeneratedTableType( container->Type() ) : IsGeneratedTableCell( *optItem ) ) )
        {
            status.set_code( ItemStatusCode::ISC_IMMUTABLE );
            status.set_error_message( fmt::format( "cells of generated table {} cannot be modified",
                                                   ( aCreate ? container->m_Uuid : ( *optItem )->GetParent()->m_Uuid )
                                                           .AsStdString() ) );
            aItemHandler( status, anyItem );
            continue;
        }

        if( aCreate
            && !item->FitsEnabledLayers( board->GetEnabledLayers(), board->GetCopperLayerCount() ) )
        {
            status.set_code( ItemStatusCode::ISC_INVALID_DATA );
            status.set_error_message( "attempted to add item with no overlapping layers with the board" );
            aItemHandler( status, anyItem );
            continue;
        }

        status.set_code( ItemStatusCode::ISC_OK );
        google::protobuf::Any newItem;

        if( item->Type() == PCB_GROUP_T )
            static_cast<PCB_GROUP*>( item.get() )->FinalizeGroupDeserialization();

        if( aCreate )
        {
            if( item->Type() == PCB_TABLECELL_T )
            {
                PCB_TABLE* table = dynamic_cast<PCB_TABLE*>( container );

                if( !table )
                {
                    status.set_code( ItemStatusCode::ISC_INVALID_DATA );
                    status.set_error_message( "a table cell must target a table container" );
                    aItemHandler( status, anyItem );
                    continue;
                }

                PCB_TABLECELL* cell = static_cast<PCB_TABLECELL*>( item.release() );
                commit->Modify( table );
                table->AddCell( cell );
                cell->Serialize( newItem );
            }
            else
            {
                if( item->Type() == PCB_FOOTPRINT_T || BaseType( item->Type() ) == PCB_TABLE_T )
                {
                    // Ensure children have unique identifiers; in case the API client created
                    // this new item by cloning an existing one and only changing the parent UUID.
                    item->RunOnChildren(
                            []( BOARD_ITEM* aChild )
                            {
                                aChild->ResetUuid();
                            },
                            RECURSE );
                }

                BOARD_ITEM* newBoardItem = item.get();
                item->Serialize( newItem );

                // BOARD_COMMIT records footprint children at the parent-footprint undo level in
                // the board editor.  Insert a child into that parent explicitly or the commit
                // contains only a parent image and the created child is lost from the footprint.
                if( FOOTPRINT* parentFootprint = item->GetParentFootprint() )
                {
                    commit->Modify( parentFootprint );
                    BOARD_ITEM* child = item.release();
                    parentFootprint->Add( child );

                    if( KIGFX::VIEW* view = toolManager()->GetView() )
                        view->Add( child );
                }
                else
                {
                    commit->Add( item.release() );
                }

                if( newBoardItem->Type() == PCB_GENERATOR_T )
                {
                    if( GENERATOR_TOOL* genTool = ensureGeneratorTool() )
                        regenerateGenerators( genTool, commit, { static_cast<PCB_GENERATOR*>( newBoardItem ) }, {} );

                    // The regeneration may have added members
                    newBoardItem->Serialize( newItem );
                }
            }
        }
        else
        {
            BOARD_ITEM* boardItem = *optItem;

            if( boardItem->Type() == PCB_GENERATOR_T )
            {
                commit->Modify( boardItem );
                boardItem->Deserialize( anyItem );

                static_cast<PCB_GROUP*>( boardItem )->FinalizeGroupDeserialization();

                if( GENERATOR_TOOL* genTool = ensureGeneratorTool() )
                    regenerateGenerators( genTool, commit, { static_cast<PCB_GENERATOR*>( boardItem ) }, {} );

                boardItem->Serialize( newItem );
            }

            // A client cannot format generated cells, so the live cells hold the only formatting and a copy would
            // drop it. The message's settings are applied to the live table instead
            else if( IsGeneratedTableType( boardItem->Type() ) )
            {
                PCB_GENERATED_TABLE* table = static_cast<PCB_GENERATED_TABLE*>( boardItem );

                commit->Modify( table );
                table->ApplySettings( *static_cast<PCB_GENERATED_TABLE*>( item.get() ) );
                table->RebuildCells( *board );
                table->Serialize( newItem );
            }

            // Footprints can't be modified by CopyFrom at the moment because the commit system
            // doesn't currently know what to do with a footprint that has had its children
            // replaced with other children; which results in things like the view not having its
            // cached geometry for footprint children updated when you move a footprint around.
            // And also, groups are special because they can contain any item type, so we
            // can't use CopyFrom on them either.
            else if( boardItem->Type() == PCB_FOOTPRINT_T  || boardItem->Type() == PCB_GROUP_T )
            {
                // Save group membership before removal, since Remove() severs the relationship
                PCB_GROUP* parentGroup = dynamic_cast<PCB_GROUP*>( boardItem->GetParentGroup() );

                // A second update of the same item in one commit replaces the first one's new
                // object; it never adds a second item with the same KIID.
                for( const auto& [staged, type] : commit->StagedItems() )
                {
                    if( staged && staged != boardItem && ( type & CHT_TYPE ) == CHT_ADD
                        && staged->m_Uuid == boardItem->m_Uuid )
                    {
                        commit->Unstage( staged, nullptr );
                        break;
                    }
                }

                if( !( commit->GetStatus( boardItem ) & CHT_REMOVE ) )
                    commit->Remove( boardItem );

                item->Serialize( newItem );

                BOARD_ITEM* newBoardItem = item.release();
                commit->Add( newBoardItem );

                // Restore group membership for the newly added item
                if( parentGroup )
                    parentGroup->AddItem( newBoardItem );
            }
            else
            {
                EDA_GROUP*  parentGroup = boardItem->GetParentGroup();
                BOARD_ITEM* parent = boardItem->GetParent();

                commit->Modify( boardItem );
                boardItem->CopyFrom( item.get() );

                if( parentGroup )
                    boardItem->SetParentGroup( parentGroup );

                if( parent )
                    boardItem->SetParent( parent );

                boardItem->Serialize( newItem );
            }
        }

        aItemHandler( status, newItem );
    }

    if( !m_activeClients.count( aClientName ) )
    {
        pushCurrentCommit( aClientName, aCreate ? _( "Created items via API" )
                                                : _( "Modified items via API" ) );
    }

    return ItemRequestStatus::IRS_OK;
}


std::vector<KICAD_T> API_HANDLER_BOARD::parseRequestedItemTypes(
        const google::protobuf::RepeatedField<int>& aTypes )
{
    std::vector<KICAD_T> types;

    for( int typeRaw : aTypes )
    {
        auto typeMessage = static_cast<common::types::KiCadObjectType>( typeRaw );
        KICAD_T type = FromProtoEnum<KICAD_T>( typeMessage );

        if( type != TYPE_NOT_INIT )
            types.emplace_back( type );
    }

    return types;
}


HANDLER_RESULT<RunActionResponse> API_HANDLER_BOARD::handleRunAction(
        const HANDLER_CONTEXT<RunAction>& aCtx )
{
    // Ours when the request names the PCB editor, or names no editor and is not the schematic's
    // (eeschema.*): common actions such as undo/redo exist in both editors, and the handlers are
    // asked in no fixed order, so a request with no editor must never reach the schematic's while
    // the board is open.  An action this editor does not have goes on to the next handler.
    const std::string& action = aCtx.Request.action();
    types::FrameType   target = aCtx.Request.frame();
    bool               mine = target == types::FT_PCB_EDITOR
                              || ( target == types::FT_UNKNOWN && action.rfind( "eeschema.", 0 ) != 0 );

    if( target == types::FT_PCB_EDITOR && toolManager()
        && !toolManager()->GetActionManager()->FindAction( action ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( fmt::format( "RunAction: FT_PCB_EDITOR has no action {}", action ) );
        return tl::unexpected( e );
    }

    if( !mine || ( toolManager() && !toolManager()->GetActionManager()->FindAction( action ) ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "RunAction" ) )
        return tl::unexpected( *headless );

    // A routing plan's approval is the person's (as ApprovePlan): never an agent's, by action either
    static const std::set<std::string> personOnly = { "pcbnew.Plan.accept", "pcbnew.Plan.reject",
                                                      "pcbnew.Plan.approveLayer",
                                                      "pcbnew.Plan.rejectLayer" };

    if( aCtx.ClientName.rfind( "agent:", 0 ) == 0 && personOnly.count( aCtx.Request.action() ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( "approval is the person's: ask them to approve it in KiCad or in "
                             "Backplane" );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    RunActionResponse response;
    MDW_SILENT_SAVE silent;

    // By name only: the action keeps its own parameter (showFootprintEditor's frame type and
    // the like).  A second argument is that parameter now, not the old "run now" flag; `true`
    // there made every parameterised action read a bool (FRAME_T 0, the schematic, for
    // showFootprintEditor).
    if( toolManager()->RunAction( aCtx.Request.action() ) )
        response.set_status( RunActionStatus::RAS_OK );
    else
        response.set_status( RunActionStatus::RAS_INVALID );

    return response;
}


HANDLER_RESULT<GetItemsResponse> API_HANDLER_BOARD::handleGetItemsById(
        const HANDLER_CONTEXT<GetItemsById>& aCtx )
{
    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    GetItemsResponse response;

    std::vector<BOARD_ITEM*> items;

    for( const kiapi::common::types::KIID& id : aCtx.Request.items() )
    {
        if( std::optional<BOARD_ITEM*> item = getItemById( KIID( id.value() ) ) )
            items.emplace_back( *item );
    }

    if( items.empty() )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( "none of the requested IDs were found or valid" );
        return tl::unexpected( e );
    }

    for( const BOARD_ITEM* item : items )
    {
        google::protobuf::Any itemBuf;
        item->Serialize( itemBuf );
        response.mutable_items()->Add( std::move( itemBuf ) );
    }

    response.set_status( ItemRequestStatus::IRS_OK );
    return response;
}


HANDLER_RESULT<SelectionResponse> API_HANDLER_BOARD::handleGetSelection(
            const HANDLER_CONTEXT<GetSelection>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "GetSelection" ) )
        return tl::unexpected( *headless );

    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    std::set<KICAD_T> filter;

    for( KICAD_T type : parseRequestedItemTypes( aCtx.Request.types() ) )
    {
        filter.insert( type );

        if( type == PCB_DIMENSION_T )
        {
            filter.insert( PCB_DIM_ALIGNED_T );
            filter.insert( PCB_DIM_ORTHOGONAL_T );
            filter.insert( PCB_DIM_RADIAL_T );
            filter.insert( PCB_DIM_LEADER_T );
            filter.insert( PCB_DIM_CENTER_T );
        }
    }

    TOOL_MANAGER* mgr = toolManager();
    PCB_SELECTION_TOOL* selectionTool = mgr->GetTool<PCB_SELECTION_TOOL>();

    SelectionResponse response;

    for( EDA_ITEM* item : selectionTool->GetSelection() )
    {
        if( filter.empty() || filter.contains( item->Type() ) )
            item->Serialize( *response.add_items() );
    }

    return response;
}


HANDLER_RESULT<Empty> API_HANDLER_BOARD::handleClearSelection(
        const HANDLER_CONTEXT<ClearSelection>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "ClearSelection" ) )
        return tl::unexpected( *headless );

    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    TOOL_MANAGER* mgr = toolManager();
    mgr->RunAction( ACTIONS::selectionClear );
    m_frame->Refresh();

    return Empty();
}


HANDLER_RESULT<SelectionResponse> API_HANDLER_BOARD::handleAddToSelection(
        const HANDLER_CONTEXT<AddToSelection>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "AddToSelection" ) )
        return tl::unexpected( *headless );

    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    TOOL_MANAGER* mgr = toolManager();
    PCB_SELECTION_TOOL* selectionTool = mgr->GetTool<PCB_SELECTION_TOOL>();

    std::vector<EDA_ITEM*> toAdd;

    for( const types::KIID& id : aCtx.Request.items() )
    {
        if( std::optional<BOARD_ITEM*> item = getItemById( KIID( id.value() ) ) )
            toAdd.emplace_back( *item );
    }

    selectionTool->AddItemsToSel( &toAdd );
    m_frame->Refresh();

    SelectionResponse response;

    for( EDA_ITEM* item : selectionTool->GetSelection() )
        item->Serialize( *response.add_items() );

    return response;
}


HANDLER_RESULT<Empty> API_HANDLER_BOARD::handleFocusOnItems( const HANDLER_CONTEXT<FocusOnItems>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "FocusOnItems" ) )
        return tl::unexpected( *headless );

    if( HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.document() ); !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    if( aCtx.Request.items().empty() )
        return tl::unexpected( MakeResponseStatus( AS_BAD_REQUEST, "no items were given to focus on" ) );

    std::optional<BOX2I>     bbox;
    std::vector<std::string> missing;

    for( const types::KIID& idMsg : aCtx.Request.items() )
    {
        std::optional<BOARD_ITEM*> item = getItemById( KIID( idMsg.value() ) );

        if( !item )
        {
            missing.push_back( idMsg.value() );
            continue;
        }

        if( bbox )
            bbox->Merge( ( *item )->GetBoundingBox() );
        else
            bbox = ( *item )->GetBoundingBox();
    }

    if( !missing.empty() )
    {
        return tl::unexpected(
                MakeResponseStatus( AS_BAD_REQUEST, fmt::format( "the items {} are not in the requested document",
                                                                 fmt::join( missing, ", " ) ) ) );
    }

    if( aCtx.Request.has_margin() )
        bbox->Inflate( UnpackDistance( aCtx.Request.margin() ) );

    toolManager()->GetTool<COMMON_TOOLS>()->ZoomFitBox( *bbox );

    return Empty();
}


HANDLER_RESULT<SelectionResponse> API_HANDLER_BOARD::handleRemoveFromSelection(
        const HANDLER_CONTEXT<RemoveFromSelection>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "RemoveFromSelection" ) )
        return tl::unexpected( *headless );

    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    TOOL_MANAGER* mgr = toolManager();
    PCB_SELECTION_TOOL* selectionTool = mgr->GetTool<PCB_SELECTION_TOOL>();

    std::vector<EDA_ITEM*> toRemove;

    for( const types::KIID& id : aCtx.Request.items() )
    {
        if( std::optional<BOARD_ITEM*> item = getItemById( KIID( id.value() ) ) )
            toRemove.emplace_back( *item );
    }

    selectionTool->RemoveItemsFromSel( &toRemove );
    m_frame->Refresh();

    SelectionResponse response;

    for( EDA_ITEM* item : selectionTool->GetSelection() )
        item->Serialize( *response.add_items() );

    return response;
}


HANDLER_RESULT<BoardStackupResponse> API_HANDLER_BOARD::handleGetStackup(
        const HANDLER_CONTEXT<GetBoardStackup>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    BoardStackupResponse response;

    board::PackBoardStackup( *board(), *response.mutable_stackup() );

    return response;
}


HANDLER_RESULT<BoardEnabledLayersResponse> API_HANDLER_BOARD::handleGetBoardEnabledLayers(
        const HANDLER_CONTEXT<GetBoardEnabledLayers>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    BoardEnabledLayersResponse response;

    BOARD* board = this->board();
    int copperLayerCount = board->GetCopperLayerCount();

    response.set_copper_layer_count( copperLayerCount );

    LSET enabled = board->GetEnabledLayers();

    // The Rescue layer is an internal detail and should be hidden from the API
    enabled.reset( Rescue );

    // Just in case this is out of sync; the API should always return the expected copper layers
    enabled |= LSET::AllCuMask( copperLayerCount );

    board::PackLayerSet( *response.mutable_layers(), enabled );

    return response;
}


HANDLER_RESULT<GraphicsDefaultsResponse> API_HANDLER_BOARD::handleGetGraphicsDefaults(
        const HANDLER_CONTEXT<GetGraphicsDefaults>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    const BOARD_DESIGN_SETTINGS& bds = board()->GetDesignSettings();
    GraphicsDefaultsResponse response;

    // TODO: This should change to be an enum class
    constexpr std::array<kiapi::board::BoardLayerClass, LAYER_CLASS_COUNT> classOrder = {
        kiapi::board::BLC_SILKSCREEN,
        kiapi::board::BLC_COPPER,
        kiapi::board::BLC_EDGES,
        kiapi::board::BLC_COURTYARD,
        kiapi::board::BLC_FABRICATION,
        kiapi::board::BLC_OTHER
    };

    for( int i = 0; i < LAYER_CLASS_COUNT; ++i )
    {
        kiapi::board::BoardLayerGraphicsDefaults* l = response.mutable_defaults()->add_layers();

        l->set_layer( classOrder[i] );
        l->mutable_line_thickness()->set_value_nm( bds.m_LineThickness[i] );

        kiapi::common::types::TextAttributes* text = l->mutable_text();
        text->mutable_size()->set_x_nm( bds.m_TextSize[i].x );
        text->mutable_size()->set_y_nm( bds.m_TextSize[i].y );
        text->mutable_stroke_width()->set_value_nm( bds.m_TextThickness[i] );
        text->set_italic( bds.m_TextItalic[i] );
        text->set_keep_upright( bds.m_TextUpright[i] );
    }

    return response;
}


HANDLER_RESULT<GetBoundingBoxResponse> API_HANDLER_BOARD::handleGetBoundingBox(
        const HANDLER_CONTEXT<GetBoundingBox>& aCtx )
{
    if( !validateItemHeaderDocument( aCtx.Request.header() ) )
    {
        ApiResponseStatus e;
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    GetBoundingBoxResponse response;
    bool includeText = aCtx.Request.mode() == BoundingBoxMode::BBM_ITEM_AND_CHILD_TEXT;

    for( const types::KIID& idMsg : aCtx.Request.items() )
    {
        KIID id( idMsg.value() );
        std::optional<BOARD_ITEM*> optItem = getItemById( id );

        if( !optItem )
            continue;

        BOARD_ITEM* item = *optItem;
        BOX2I bbox;

        if( item->Type() == PCB_FOOTPRINT_T )
            bbox = static_cast<FOOTPRINT*>( item )->GetBoundingBox( includeText );
        else
            bbox = item->GetBoundingBox();

        response.add_items()->set_value( idMsg.value() );
        PackBox2( *response.add_boxes(), bbox );
    }

    return response;
}


HANDLER_RESULT<BoardBoundingBoxResponse>
API_HANDLER_BOARD::handleGetBoardBoundingBox( const HANDLER_CONTEXT<GetBoardBoundingBox>& aCtx )
{
    if( HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() ); !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    BoardBoundingBoxResponse response;
    BOX2I                    bbox;

    switch( aCtx.Request.mode() )
    {
    case BoardBoundingBoxMode::BBBM_ALL_ITEMS:            bbox = board()->ComputeBoundingBox( false, false ); break;
    case BoardBoundingBoxMode::BBBM_PHYSICAL_LAYERS_ONLY: bbox = board()->ComputeBoundingBox( false, true );  break;
    case BoardBoundingBoxMode::BBBM_BOARD_EDGES_ONLY:     bbox = board()->GetBoardEdgesBoundingBox();         break;
    default:
        return tl::unexpected( MakeResponseStatus( AS_BAD_REQUEST, "invalid bounding box mode requested" ) );
    }

    PackBox2( *response.mutable_box(), bbox );

    return response;
}


HANDLER_RESULT<PadShapeAsPolygonResponse> API_HANDLER_BOARD::handleGetPadShapeAsPolygon(
        const HANDLER_CONTEXT<GetPadShapeAsPolygon>& aCtx )
{
    if( HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );
        !documentValidation )
    {
        return tl::unexpected( documentValidation.error() );
    }

    PadShapeAsPolygonResponse response;
    PCB_LAYER_ID layer = FromProtoEnum<PCB_LAYER_ID, board::types::BoardLayer>( aCtx.Request.layer() );

    for( const types::KIID& padRequest : aCtx.Request.pads() )
    {
        KIID id( padRequest.value() );
        std::optional<BOARD_ITEM*> optPad = getItemById( id );

        if( !optPad || ( *optPad )->Type() != PCB_PAD_T )
            continue;

        response.add_pads()->set_value( padRequest.value() );

        PAD* pad = static_cast<PAD*>( *optPad );
        SHAPE_POLY_SET poly;
        pad->TransformShapeToPolygon( poly, pad->Padstack().EffectiveLayerFor( layer ), 0,
                                      pad->GetMaxError(), ERROR_INSIDE );

        types::PolygonWithHoles* polyMsg = response.mutable_polygons()->Add();
        PackPolyLine( *polyMsg->mutable_outline(), poly.COutline( 0 ) );
    }

    return response;
}


HANDLER_RESULT<PadstackPresenceResponse> API_HANDLER_BOARD::handleCheckPadstackPresenceOnLayers(
        const HANDLER_CONTEXT<CheckPadstackPresenceOnLayers>& aCtx )
{
    using board::types::BoardLayer;

    if( HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );
        !documentValidation )
    {
        return tl::unexpected( documentValidation.error() );
    }

    PadstackPresenceResponse response;

    LSET layers;

    for( const int layer : aCtx.Request.layers() )
    {
        PCB_LAYER_ID pcbLayer = FromProtoEnum<PCB_LAYER_ID, BoardLayer>( static_cast<BoardLayer>( layer ) );

        if( pcbLayer < 0 || pcbLayer >= PCB_LAYER_ID_COUNT )
            continue;

        layers.set( pcbLayer );
    }

    for( const types::KIID& padRequest : aCtx.Request.items() )
    {
        KIID id( padRequest.value() );
        std::optional<BOARD_ITEM*> optItem = getItemById( id );

        if( !optItem )
            continue;

        switch( ( *optItem )->Type() )
        {
        case PCB_PAD_T:
        {
            PAD* pad = static_cast<PAD*>( *optItem );

            for( PCB_LAYER_ID layer : layers )
            {
                PadstackPresenceEntry* entry = response.add_entries();
                entry->mutable_item()->set_value( pad->m_Uuid.AsStdString() );
                entry->set_layer( ToProtoEnum<PCB_LAYER_ID, BoardLayer>( layer ) );
                entry->set_presence( pad->FlashLayer( layer ) ? PSP_PRESENT : PSP_NOT_PRESENT );
            }

            break;
        }

        case PCB_VIA_T:
        {
            PCB_VIA* via = static_cast<PCB_VIA*>( *optItem );

            for( PCB_LAYER_ID layer : layers )
            {
                PadstackPresenceEntry* entry = response.add_entries();
                entry->mutable_item()->set_value( via->m_Uuid.AsStdString() );
                entry->set_layer( ToProtoEnum<PCB_LAYER_ID, BoardLayer>( layer ) );
                entry->set_presence( via->FlashLayer( layer ) ? PSP_PRESENT : PSP_NOT_PRESENT );
            }

            break;
        }

        default:
            break;
        }
    }

    return response;
}


HANDLER_RESULT<ExpandTextVariablesResponse> API_HANDLER_BOARD::handleExpandTextVariables(
    const HANDLER_CONTEXT<ExpandTextVariables>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.document() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    ExpandTextVariablesResponse reply;
    BOARD* board = this->board();

    std::function<bool( wxString* )> textResolver =
            [&]( wxString* token ) -> bool
            {
                // Handles m_board->GetTitleBlock() *and* m_board->GetProject()
                return board->ResolveTextVar( token, 0 );
            };

    for( const std::string& textMsg : aCtx.Request.text() )
    {
        wxString text = ExpandTextVars( wxString::FromUTF8( textMsg ), &textResolver, INTERNAL );

        if( aCtx.Request.expand_env_vars() )
            text = ExpandEnvVarSubstitutions( text, board->GetProject() );

        reply.add_text( text.ToUTF8() );
    }

    return reply;
}


HANDLER_RESULT<Empty> API_HANDLER_BOARD::handleInteractiveMoveItems(
        const HANDLER_CONTEXT<InteractiveMoveItems>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "InteractiveMoveItems" ) )
        return tl::unexpected( *headless );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    TOOL_MANAGER* mgr = toolManager();
    std::vector<EDA_ITEM*> toSelect;

    for( const kiapi::common::types::KIID& id : aCtx.Request.items() )
    {
        if( std::optional<BOARD_ITEM*> item = getItemById( KIID( id.value() ) ) )
            toSelect.emplace_back( static_cast<EDA_ITEM*>( *item ) );
    }

    if( toSelect.empty() )
    {
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_BAD_REQUEST );
        e.set_error_message( fmt::format( "None of the given items exist on the board",
                                          aCtx.Request.board().board_filename() ) );
        return tl::unexpected( e );
    }

    PCB_SELECTION_TOOL* selectionTool = mgr->GetTool<PCB_SELECTION_TOOL>();
    selectionTool->GetSelection().SetReferencePoint( toSelect[0]->GetPosition() );

    mgr->RunAction( ACTIONS::selectionClear );
    mgr->RunAction<EDA_ITEMS*>( ACTIONS::selectItems, &toSelect );

    COMMIT* commit = getCurrentCommit( aCtx.ClientName );
    mgr->PostAPIAction( PCB_ACTIONS::move, commit );

    return Empty();
}


HANDLER_RESULT<FlipItemsResponse> API_HANDLER_BOARD::handleFlipItems(
        const HANDLER_CONTEXT<FlipItems>& aCtx )
{
    auto containerResult = validateItemHeaderDocument( aCtx.Request.header() );

    if( !containerResult && containerResult.error().status() == ApiStatusCode::AS_UNHANDLED )
    {
        // No message needed for AS_UNHANDLED; this is an internal flag for the API server
        ApiResponseStatus e;
        e.set_status( ApiStatusCode::AS_UNHANDLED );
        return tl::unexpected( e );
    }
    else if( !containerResult )
    {
        return tl::unexpected( containerResult.error() );
    }

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    FLIP_DIRECTION flipDirection = FromProtoEnum<FLIP_DIRECTION, BoardFlipDirection>(
            aCtx.Request.direction() );

    FlipItemsResponse response;
    response.mutable_header()->CopyFrom( aCtx.Request.header() );

    BOARD_COMMIT* commit = static_cast<BOARD_COMMIT*>( getCurrentCommit( aCtx.ClientName ) );

    bool anyModified = false;

    for( const types::KIID& id : aCtx.Request.items() )
    {
        ItemFlipResult* result = response.add_flipped_items();

        std::optional<BOARD_ITEM*> optItem = getItemById( KIID( id.value() ) );

        if( !optItem )
        {
            result->mutable_status()->set_code( ItemStatusCode::ISC_NONEXISTENT );
            result->mutable_status()->set_error_message(
                    fmt::format( "an item with UUID {} does not exist", id.value() ) );
            continue;
        }

        BOARD_ITEM* boardItem = *optItem;

        static const std::set<KICAD_T> flippableTypes = {
            PCB_FOOTPRINT_T,
            PCB_PAD_T,
            PCB_SHAPE_T,
            PCB_REFERENCE_IMAGE_T,
            PCB_FIELD_T,
            PCB_GENERATOR_T,
            PCB_TEXT_T,
            PCB_TEXTBOX_T,
            PCB_TABLE_T,
            PCB_DRILL_CHART_T,
            PCB_STACKUP_TABLE_T,
            PCB_DRILL_MAP_T,
            PCB_TRACE_T,
            PCB_VIA_T,
            PCB_ARC_T,
            PCB_ZONE_T,
            PCB_GROUP_T,
            PCB_BARCODE_T,
            PCB_GRID_ITEM_T,
            PCB_MARKER_T,
            PCB_POINT_T,
            PCB_TARGET_T,
            PCB_DIM_ALIGNED_T,
            PCB_DIM_LEADER_T,
            PCB_DIM_CENTER_T,
            PCB_DIM_RADIAL_T,
            PCB_DIM_ORTHOGONAL_T,
        };

        KICAD_T itemType = boardItem->Type();

        if( !flippableTypes.contains( itemType ) )
        {
            result->mutable_status()->set_code( ItemStatusCode::ISC_INVALID_TYPE );
            result->mutable_status()->set_error_message(
                    fmt::format( "items of type {} cannot be flipped",
                                 magic_enum::enum_name( itemType ) ) );
            continue;
        }

        commit->Modify( boardItem, nullptr, RECURSE_MODE::RECURSE );
        boardItem->Flip( boardItem->GetPosition(), flipDirection );
        boardItem->Normalize();

        // Maybe this should be in FOOTPRINT::Normalize?
        if( boardItem->Type() == PCB_FOOTPRINT_T )
            static_cast<FOOTPRINT*>( boardItem )->InvalidateComponentClassCache();

        anyModified = true;

        google::protobuf::Any itemBuf;
        boardItem->Serialize( itemBuf );
        *result->mutable_item() = std::move( itemBuf );

        result->mutable_status()->set_code( ItemStatusCode::ISC_OK );
    }

    response.set_status( ItemRequestStatus::IRS_OK );

    if( anyModified && !m_activeClients.count( aCtx.ClientName ) )
        pushCurrentCommit( aCtx.ClientName, _( "Flipped items via API" ) );

    return response;
}


HANDLER_RESULT<SavedDocumentResponse> API_HANDLER_BOARD::handleSaveDocumentToString(
        const HANDLER_CONTEXT<SaveDocumentToString>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.document() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    SavedDocumentResponse response;
    response.mutable_document()->CopyFrom( aCtx.Request.document() );

    CLIPBOARD_IO io;
    io.SetWriter(
        [&]( const wxString& aData )
        {
            response.set_contents( aData.ToUTF8() );
        } );

    io.SaveBoard( wxEmptyString, *board(), nullptr );

    return response;
}


HANDLER_RESULT<SavedSelectionResponse> API_HANDLER_BOARD::handleSaveSelectionToString(
        const HANDLER_CONTEXT<SaveSelectionToString>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "SaveSelectionToString" ) )
        return tl::unexpected( *headless );

    RefreshGeneratedTables( *board() );

    SavedSelectionResponse response;

    TOOL_MANAGER* mgr = toolManager();
    PCB_SELECTION_TOOL* selectionTool = mgr->GetTool<PCB_SELECTION_TOOL>();
    PCB_SELECTION& selection = selectionTool->GetSelection();

    CLIPBOARD_IO io;
    io.SetWriter(
        [&]( const wxString& aData )
        {
            response.set_contents( aData.ToUTF8() );
        } );

    io.SetBoard( board() );
    io.SaveSelection( selection, thisDocumentType() == kiapi::common::types::DOCTYPE_FOOTPRINT );

    return response;
}


HANDLER_RESULT<CreateItemsResponse> API_HANDLER_BOARD::handleParseAndCreateItemsFromString(
        const HANDLER_CONTEXT<ParseAndCreateItemsFromString>& aCtx )
{
    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.document() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    CreateItemsResponse response;
    return response;
}


HANDLER_RESULT<BoardLayers> API_HANDLER_BOARD::handleGetVisibleLayers( const HANDLER_CONTEXT<GetVisibleLayers>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "GetVisibleLayers" ) )
        return tl::unexpected( *headless );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    BoardLayers response;

    for( PCB_LAYER_ID layer : LSET( board()->GetEnabledLayers() & board()->GetVisibleLayers() ) )
        response.add_layers( ToProtoEnum<PCB_LAYER_ID, board::types::BoardLayer>( layer ) );

    return response;
}


HANDLER_RESULT<Empty> API_HANDLER_BOARD::handleSetVisibleLayers( const HANDLER_CONTEXT<SetVisibleLayers>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "SetVisibleLayers" ) )
        return tl::unexpected( *headless );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    LSET visible;
    LSET enabled = board()->GetEnabledLayers();

    for( int layerIdx : aCtx.Request.layers() )
    {
        PCB_LAYER_ID layer =
                FromProtoEnum<PCB_LAYER_ID>( static_cast<board::types::BoardLayer>( layerIdx ) );

        if( enabled.Contains( layer ) )
            visible.set( layer );
    }

    board()->SetVisibleLayers( visible );

    PCB_BASE_EDIT_FRAME* editFrame = static_cast<PCB_BASE_EDIT_FRAME*>( m_frame );
    editFrame->GetAppearancePanel()->OnBoardChanged();
    editFrame->GetCanvas()->SyncLayersVisibility( board() );
    editFrame->Refresh();
    return Empty();
}


HANDLER_RESULT<BoardLayerResponse> API_HANDLER_BOARD::handleGetActiveLayer(
        const HANDLER_CONTEXT<GetActiveLayer>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "GetActiveLayer" ) )
        return tl::unexpected( *headless );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    PCB_BASE_EDIT_FRAME* editFrame = static_cast<PCB_BASE_EDIT_FRAME*>( m_frame );

    BoardLayerResponse response;
    response.set_layer(
            ToProtoEnum<PCB_LAYER_ID, board::types::BoardLayer>( editFrame->GetActiveLayer() ) );

    return response;
}


HANDLER_RESULT<Empty> API_HANDLER_BOARD::handleSetActiveLayer(
        const HANDLER_CONTEXT<SetActiveLayer>& aCtx )
{
    if( std::optional<ApiResponseStatus> headless = checkForHeadless( "SetActiveLayer" ) )
        return tl::unexpected( *headless );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    PCB_LAYER_ID layer = FromProtoEnum<PCB_LAYER_ID>( aCtx.Request.layer() );

    if( !board()->GetEnabledLayers().Contains( layer ) )
    {
        ApiResponseStatus err;
        err.set_status( ApiStatusCode::AS_BAD_REQUEST );
        err.set_error_message( fmt::format( "Layer {} is not a valid layer for the given board",
                                            magic_enum::enum_name( layer ) ) );
        return tl::unexpected( err );
    }

    PCB_BASE_EDIT_FRAME* editFrame = static_cast<PCB_BASE_EDIT_FRAME*>( m_frame );
    editFrame->SetActiveLayer( layer );
    return Empty();
}


HANDLER_RESULT<kiapi::backplane::SaveFootprintToLibraryResponse>
API_HANDLER_BOARD::handleSaveFootprintToLibrary(
        const HANDLER_CONTEXT<kiapi::backplane::SaveFootprintToLibrary>& aCtx )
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
        return badRequest( "SaveFootprintToLibrary needs `board` (the board's DocumentSpecifier)" );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    if( !aCtx.Request.has_footprint_id() || aCtx.Request.footprint_id().value().empty() )
        return badRequest( "footprint_id is required" );

    const KIID fpId( aCtx.Request.footprint_id().value() );

    if( fpId == niluuid )
        return badRequest( fmt::format( "invalid footprint_id '{}'", aCtx.Request.footprint_id().value() ) );

    std::optional<BOARD_ITEM*> optItem = getItemById( fpId );

    if( !optItem )
        return badRequest( fmt::format( "footprint '{}' not found on board", aCtx.Request.footprint_id().value() ) );

    if( ( *optItem )->Type() != PCB_FOOTPRINT_T )
    {
        return badRequest( fmt::format( "item '{}' is not a footprint (type {})",
                                        aCtx.Request.footprint_id().value(),
                                        magic_enum::enum_name( ( *optItem )->Type() ) ) );
    }

    FOOTPRINT* srcFp = static_cast<FOOTPRINT*>( *optItem );

    wxString libSpec = wxString::FromUTF8( aCtx.Request.library() );
    libSpec.Trim( true ).Trim( false );

    if( libSpec.IsEmpty() )
        return badRequest( "library nickname or path is required" );

    wxString fpName = wxString::FromUTF8( aCtx.Request.name() );
    fpName.Trim( true ).Trim( false );

    if( fpName.IsEmpty() )
        fpName = srcFp->GetFPID().GetUniStringLibItemName();

    if( fpName.IsEmpty() )
        fpName = srcFp->GetValue();

    if( fpName.IsEmpty() )
        return badRequest( "footprint name is required" );

    if( fpName.Contains( wxS( '/' ) ) || fpName.Contains( wxS( '\\' ) ) || fpName.Contains( wxS( ':' ) )
        || fpName == wxS( "." ) || fpName == wxS( ".." ) || fpName.Contains( wxS( ".." ) ) )
    {
        return badRequest( fmt::format( "invalid footprint name '{}'", fpName.ToStdString() ) );
    }

    // Clone and strip all board-instance state while preserving pads, graphics, zones, fields, and 3D models.
    std::unique_ptr<FOOTPRINT> fpCopy( static_cast<FOOTPRINT*>( srcFp->Clone() ) );
    fpCopy->SetParent( nullptr );
    fpCopy->SetParentGroup( nullptr );
    fpCopy->SetLink( niluuid );
    fpCopy->ClearFlags();
    fpCopy->SetLocked( false );
    fpCopy->SetIsPlaced( false );
    fpCopy->SetNeedsPlaced( false );
    fpCopy->RunOnChildren(
            []( BOARD_ITEM* aChild )
            {
                aChild->ClearFlags();
            },
            RECURSE_MODE::RECURSE );

    fpCopy->ClearAllNets();
    fpCopy->SetPath( KIID_PATH() );
    fpCopy->SetSheetname( wxEmptyString );
    fpCopy->SetSheetfile( wxEmptyString );
    fpCopy->SetUnitInfo( {} );
    fpCopy->SetVariants( {} );

    fpCopy->SetTransformScale( 1.0, 1.0 );
    fpCopy->SetPosition( VECTOR2I( 0, 0 ) );

    if( fpCopy->GetLayer() != F_Cu )
        fpCopy->Flip( VECTOR2I( 0, 0 ), FLIP_DIRECTION::LEFT_RIGHT );

    fpCopy->SetOrientation( ANGLE_0 );

    fpCopy->RunOnChildren(
            []( BOARD_ITEM* aChild )
            {
                if( aChild->Type() == PCB_TEXT_T || aChild->Type() == PCB_FIELD_T )
                    static_cast<PCB_TEXT*>( aChild )->KeepUpright();
            },
            RECURSE_MODE::RECURSE );

    fpCopy->SetReference( wxS( "REF**" ) );
    fpCopy->SetValue( fpName );
    fpCopy->Reference().SetTextAngle( ANGLE_0 );
    fpCopy->Value().SetTextAngle( ANGLE_0 );

    if( PCB_FIELD* fpField = fpCopy->GetField( FIELD_T::FOOTPRINT ) )
        fpField->SetText( wxEmptyString );

    fpCopy->SetFPID( LIB_ID( wxEmptyString, fpName ) );

    FOOTPRINT_LIBRARY_ADAPTER* adapter = PROJECT_PCB::FootprintLibAdapter( &project() );

    if( adapter )
        adapter->Manager().ReloadChangedTables( LIBRARY_TABLE_TYPE::FOOTPRINT );

    const wxString prettyExt = wxString::FromUTF8( FILEEXT::KiCadFootprintLibPathExtension );
    const bool     looksLikePath = libSpec.Contains( wxS( '/' ) ) || libSpec.Contains( wxS( '\\' ) )
                               || libSpec.Contains( wxS( "${" ) )
                               || wxFileName( libSpec ).GetExt().CmpNoCase( prettyExt ) == 0;

    wxString resolvedNickname;
    wxString libPath;

    if( !looksLikePath )
    {
        if( !adapter )
            return badRequest( "footprint library adapter is not available" );

        std::optional<LIBRARY_TABLE_ROW*> row = adapter->GetRow( libSpec );

        if( !row )
        {
            return badRequest( fmt::format(
                    "footprint library '{}' not found in library tables (add it with AddLibraryTableEntry or pass a .pretty path)",
                    libSpec.ToStdString() ) );
        }

        if( ( *row )->Disabled() )
            return badRequest( fmt::format( "footprint library '{}' is disabled", libSpec.ToStdString() ) );

        resolvedNickname = ( *row )->Nickname();
        libPath = LIBRARY_MANAGER::ExpandURI( ( *row )->URI(), project() );
    }
    else
    {
        wxString expanded = ExpandEnvVarSubstitutions( libSpec, &project() );
        wxFileName dirFn( expanded );

        if( !dirFn.IsAbsolute() && !project().GetProjectDirectory().IsEmpty() )
            dirFn.MakeAbsolute( project().GetProjectDirectory() );
        else
            dirFn.MakeAbsolute();

        libPath = dirFn.GetFullPath();

        if( adapter )
        {
            if( std::optional<LIBRARY_TABLE_ROW*> row = adapter->FindRowByURI( libPath );
                row && !( *row )->Disabled() )
            {
                resolvedNickname = ( *row )->Nickname();
            }
        }
    }

    if( PCB_IO_MGR::GuessPluginTypeFromLibPath( libPath ) == PCB_IO_MGR::LEGACY )
    {
        return badRequest( fmt::format( "legacy footprint library '{}' is read-only", libSpec.ToStdString() ) );
    }

    if( !wxDir::Exists( libPath ) )
    {
        if( aCtx.Request.create_library_if_missing() )
        {
            if( !wxFileName::Mkdir( libPath, wxS_DIR_DEFAULT, wxPATH_MKDIR_FULL ) )
            {
                return badRequest( fmt::format( "failed to create footprint library directory '{}'",
                                                libPath.ToStdString() ) );
            }
        }
        else
        {
            return badRequest( fmt::format( "footprint library directory '{}' does not exist",
                                            libPath.ToStdString() ) );
        }
    }

    wxFileName outFile( libPath, fpName, wxString::FromUTF8( FILEEXT::KiCadFootprintFileExtension ) );
    const bool overwrite = aCtx.Request.overwrite();

    kiapi::backplane::SaveFootprintToLibraryResponse response;
    response.mutable_lib_id()->set_library_nickname( resolvedNickname.ToUTF8() );
    response.mutable_lib_id()->set_entry_name( fpName.ToUTF8() );
    response.set_file_path( outFile.GetFullPath().ToUTF8() );

    if( !overwrite && outFile.FileExists() )
    {
        response.set_saved( false );
        response.set_already_exists( true );
        return response;
    }

    try
    {
        if( !resolvedNickname.IsEmpty() && adapter )
        {
            adapter->LoadLibraryEntry( resolvedNickname );

            if( !adapter->IsFootprintLibWritable( resolvedNickname ) )
            {
                return badRequest( fmt::format( "footprint library '{}' is read-only",
                                                resolvedNickname.ToStdString() ) );
            }

            FOOTPRINT_LIBRARY_ADAPTER::SAVE_T saveResult =
                    adapter->SaveFootprint( resolvedNickname, fpCopy.get(), overwrite );

            if( saveResult == FOOTPRINT_LIBRARY_ADAPTER::SAVE_SKIPPED )
            {
                if( !overwrite && ( outFile.FileExists() || adapter->FootprintExists( resolvedNickname, fpName ) ) )
                {
                    response.set_saved( false );
                    response.set_already_exists( true );
                    return response;
                }

                return badRequest( fmt::format( "failed to save footprint '{}' to library '{}'",
                                                fpName.ToStdString(), resolvedNickname.ToStdString() ) );
            }
        }
        else
        {
            IO_RELEASER<PCB_IO> plugin( PCB_IO_MGR::FindPlugin( PCB_IO_MGR::KICAD_SEXP ) );

            if( !plugin )
                return badRequest( "KiCad S-expression footprint plugin is not available" );

            if( !plugin->IsLibraryWritable( libPath ) )
                return badRequest( fmt::format( "footprint library '{}' is read-only", libPath.ToStdString() ) );

            plugin->FootprintSave( libPath, fpCopy.get() );
        }
    }
    catch( const IO_ERROR& ioe )
    {
        return badRequest( fmt::format( "failed to save footprint '{}': {}", fpName.ToStdString(),
                                        ioe.What().ToStdString() ) );
    }

    if( aCtx.Request.relink_board_footprint() && !resolvedNickname.IsEmpty() )
    {
        BOARD_COMMIT* commit = static_cast<BOARD_COMMIT*>( getCurrentCommit( aCtx.ClientName ) );
        commit->Modify( srcFp );
        srcFp->SetFPID( LIB_ID( resolvedNickname, fpName ) );

        if( !m_activeClients.count( aCtx.ClientName ) )
            pushCurrentCommit( aCtx.ClientName, _( "Relinked footprint to library via API" ) );
    }

    response.set_saved( true );
    response.set_already_exists( false );
    return response;
}
