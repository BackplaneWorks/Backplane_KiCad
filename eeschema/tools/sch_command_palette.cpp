/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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

#include <tools/sch_command_palette.h>

#include <memory>

#include <bitmaps.h>
#include <sch_draw_panel.h>
#include <sch_edit_frame.h>
#include <sch_screen.h>
#include <sch_sheet_path.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <tool/actions.h>
#include <tool/tool_manager.h>
#include <tools/sch_actions.h>
#include <tools/sch_selection_tool.h>
#include <widgets/command_palette.h>


// The modal dialog can outlive a reload. Reacquire the instance and symbol from
// their IDs, never from a stored item pointer or a possibly ambiguous reference.
static void goToPlace( SCH_EDIT_FRAME* aFrame, const KIID_PATH& aPath, const KIID& aSymbol )
{
    TOOL_MANAGER* mgr = aFrame->GetToolManager();

    if( !mgr || !aFrame->ToolStackIsEmpty() || !aFrame->Schematic().HasHierarchy() )
        return;

    auto sheet = aFrame->Schematic().Hierarchy().GetSheetPathByKIIDPath( aPath );

    if( !sheet || !sheet->LastScreen() )
        return;

    if( *sheet != aFrame->GetCurrentSheet() )
        mgr->RunAction<SCH_SHEET_PATH*>( SCH_ACTIONS::changeSheet, &*sheet );

    if( aSymbol == niluuid || aFrame->GetCurrentSheet().Path() != aPath )
        return;

    for( SCH_ITEM* item : aFrame->GetScreen()->Items().OfType( SCH_SYMBOL_T ) )
    {
        if( item->m_Uuid != aSymbol )
            continue;

        mgr->RunAction( ACTIONS::selectionClear );
        mgr->RunAction<EDA_ITEM*>( ACTIONS::selectItem, item );
        mgr->GetTool<SCH_SELECTION_TOOL>()->ZoomFitCrossProbeBBox( item->GetBoundingBox() );
        aFrame->FocusOnLocation( item->GetFocusPosition() );
        aFrame->GetCanvas()->Refresh();
        return;
    }
}


void SCH_COMMAND_PALETTE::CollectPlaces( const SCHEMATIC& aSchematic, SCH_EDIT_FRAME* aFrame,
                                         std::vector<COMMAND_PALETTE_ITEM>& aItems )
{
    if( !aSchematic.HasHierarchy() )
        return;

    const wxString variant = aSchematic.GetCurrentVariant();
    const bool     enabled = !aFrame || aFrame->ToolStackIsEmpty();

    for( const SCH_SHEET_PATH& sheet : aSchematic.Hierarchy() )
    {
        SCH_SCREEN* screen = sheet.LastScreen();

        if( !screen )
            continue;

        const auto        path = std::make_shared<const KIID_PATH>( sheet.Path() );
        const std::string key = path->AsString().ToStdString();
        const wxString    name = sheet.PathHumanReadable( false, true );

        COMMAND_PALETTE_ITEM page;
        page.entry.id = "eeschema.goto.sheet." + key;
        page.entry.scope = SCOPE_SHEET;
        page.entry.label = name;
        page.entry.category = _( "Sheet" );
        page.entry.detail = _( "Page" ) + wxS( " " ) + sheet.GetPageNumber();
        page.entry.icon = static_cast<int>( BITMAPS::add_hierarchical_subsheet );
        page.entry.enabled = enabled;

        if( aFrame )
            page.run = [aFrame, path]() { goToPlace( aFrame, *path, niluuid ); };

        aItems.push_back( std::move( page ) );

        for( SCH_ITEM* item : screen->Items().OfType( SCH_SYMBOL_T ) )
        {
            auto* symbol = static_cast<SCH_SYMBOL*>( item );
            const wxString ref = symbol->GetRef( &sheet, true );

            if( ref.empty() || ref.StartsWith( wxS( "#" ) ) )
                continue;

            const KIID           id = symbol->m_Uuid;
            COMMAND_PALETTE_ITEM place;
            place.entry.id = "eeschema.goto.symbol." + key + "/" + id.AsStdString();
            place.entry.scope = SCOPE_SYMBOL;
            place.entry.label = ref;
            place.entry.category = _( "Symbol" );
            place.entry.detail = symbol->GetValue( &sheet, FOR_GUI, variant ) + wxS( "  " ) + name;
            place.entry.icon = static_cast<int>( BITMAPS::add_symbol_to_schematic );
            place.entry.enabled = enabled;

            if( aFrame )
                place.run = [aFrame, path, id]() { goToPlace( aFrame, *path, id ); };

            aItems.push_back( std::move( place ) );
        }
    }
}


void SCH_COMMAND_PALETTE::Register()
{
    COMMAND_PALETTE::RegisterProvider( FRAME_SCH,
            []( EDA_BASE_FRAME* aFrame, std::vector<COMMAND_PALETTE_ITEM>& aItems )
            {
                if( auto* frame = dynamic_cast<SCH_EDIT_FRAME*>( aFrame ) )
                    CollectPlaces( frame->Schematic(), frame, aItems );
            } );
}
