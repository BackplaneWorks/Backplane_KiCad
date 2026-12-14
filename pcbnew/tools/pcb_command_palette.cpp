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

#include <tools/pcb_command_palette.h>

#include <bitmaps.h>
#include <board.h>
#include <footprint.h>
#include <layer_ids.h>
#include <lset.h>
#include <netinfo.h>
#include <pcb_base_frame.h>
#include <tool/actions.h>
#include <tool/tool_manager.h>
#include <tools/pcb_actions.h>
#include <tools/pcb_selection_tool.h>
#include <widgets/command_palette.h>


void PCB_COMMAND_PALETTE::CollectPlaces( BOARD* aBoard, PCB_BASE_FRAME* aFrame,
                                         std::vector<COMMAND_PALETTE_ITEM>& aItems )
{
    if( !aBoard )
        return;

    // Footprints: "@u3", "@10k", "@qfn"
    for( FOOTPRINT* footprint : aBoard->Footprints() )
    {
        if( footprint->GetReference().empty() )
            continue;

        COMMAND_PALETTE_ITEM item;
        const KIID           id = footprint->m_Uuid;

        item.entry.id = "pcbnew.goto.footprint." + id.AsStdString();
        item.entry.scope = SCOPE_FOOTPRINT;
        item.entry.label = footprint->GetReference();
        item.entry.category = _( "Footprint" );
        item.entry.icon = static_cast<int>( BITMAPS::module );

        // Shown beside the reference and searched with it
        item.entry.detail = footprint->GetValue();

        const wxString libName = footprint->GetFPID().GetLibItemName().wx_str();

        if( !libName.empty() )
            item.entry.detail += wxS( "  " ) + libName;

        if( aFrame )
        {
            item.run = [aFrame, id]()
                       {
                           // Looked up again: the item is run after the palette has closed
                           BOARD* board = aFrame->GetBoard();
                           BOARD_ITEM* found = board ? board->ResolveItem( id, true ) : nullptr;

                           if( !found )
                               return;

                           if( TOOL_MANAGER* toolMgr = aFrame->GetToolManager() )
                           {
                               toolMgr->RunAction( ACTIONS::selectionClear );
                               toolMgr->RunAction<EDA_ITEM*>( ACTIONS::selectItem, found );
                           }

                           // Zoomed to like a cross-probe, then centred and flashed
                           if( TOOL_MANAGER* toolMgr = aFrame->GetToolManager() )
                           {
                               if( PCB_SELECTION_TOOL* selTool = toolMgr->GetTool<PCB_SELECTION_TOOL>() )
                                   selTool->ZoomFitCrossProbeBBox( found->GetBoundingBox() );
                           }

                           aFrame->FocusOnItem( found );
                       };
        }

        aItems.push_back( std::move( item ) );
    }

    // Nets: "#gnd", "#usb d"
    for( NETINFO_ITEM* net : aBoard->GetNetInfo() )
    {
        // Not the no-net, and not the names made up for pins nothing connects to
        if( !net || net->GetNetCode() <= 0 || net->GetNetname().empty()
            || net->GetNetname().StartsWith( wxS( "unconnected-(" ) ) )
        {
            continue;
        }

        COMMAND_PALETTE_ITEM item;
        const int            netCode = net->GetNetCode();
        const wxString       netName = net->GetNetname();

        item.entry.id = "pcbnew.goto.net." + std::string( netName.ToUTF8() );
        item.entry.scope = SCOPE_NET;
        item.entry.label = netName;
        item.entry.category = _( "Net" );
        item.entry.icon = static_cast<int>( BITMAPS::net_highlight );

        if( aFrame )
        {
            item.run = [aFrame, netCode, netName]()
                       {
                           BOARD*        board = aFrame->GetBoard();
                           NETINFO_ITEM* found = board ? board->FindNet( netCode ) : nullptr;

                           // The same net still, not another that took its code meanwhile
                           if( !found || found->GetNetname() != netName )
                               return;

                           if( TOOL_MANAGER* toolMgr = aFrame->GetToolManager() )
                               toolMgr->RunAction<int>( PCB_ACTIONS::highlightNet, netCode );
                       };
        }

        aItems.push_back( std::move( item ) );
    }

    // Layers: ":in2", ":f.silk"
    for( PCB_LAYER_ID layer : aBoard->GetEnabledLayers().UIOrder() )
    {
        COMMAND_PALETTE_ITEM item;

        item.entry.id = "pcbnew.goto.layer." + std::to_string( static_cast<int>( layer ) );
        item.entry.scope = SCOPE_LAYER;
        item.entry.label = aBoard->GetLayerName( layer );
        item.entry.category = _( "Layer" );
        item.entry.icon = static_cast<int>( BITMAPS::layers_manager );

        // The standard name finds a layer the board has renamed
        const wxString standard = BOARD::GetStandardLayerName( layer );

        if( standard != item.entry.label )
            item.entry.detail = standard;

        if( aFrame )
        {
            item.run = [aFrame, layer]()
                       {
                           BOARD* board = aFrame->GetBoard();

                           if( board && board->IsLayerEnabled( layer ) )
                               aFrame->SetActiveLayer( layer );
                       };
        }

        aItems.push_back( std::move( item ) );
    }
}


void PCB_COMMAND_PALETTE::Register()
{
    COMMAND_PALETTE::RegisterProvider( FRAME_PCB_EDITOR,
            []( EDA_BASE_FRAME* aFrame, std::vector<COMMAND_PALETTE_ITEM>& aItems )
            {
                if( PCB_BASE_FRAME* frame = dynamic_cast<PCB_BASE_FRAME*>( aFrame ) )
                    CollectPlaces( frame->GetBoard(), frame, aItems );
            } );
}
