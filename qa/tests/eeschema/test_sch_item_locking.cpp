/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#include <boost/test/unit_test.hpp>
#include <qa_utils/file_utils.h>
#include <schematic_utils/schematic_file_util.h>
#include <settings/settings_manager.h>
#include <richio.h>
#include <sch_collectors.h>
#include <sch_commit.h>
#include <sch_group.h>
#include <sch_io/kicad_sexpr/sch_io_kicad_sexpr.h>
#include <sch_line.h>
#include <sch_screen.h>
#include <sch_shape.h>
#include <sch_sheet.h>
#include <sch_symbol.h>
#include <sch_table.h>
#include <sch_tablecell.h>
#include <sch_text.h>
#include <schematic.h>
#include <tool/tool_manager.h>
#include <tools/sch_actions.h>
#include <tools/sch_edit_tool.h>
#include <tools/sch_selection_tool.h>
#include <wx/ffile.h>


BOOST_AUTO_TEST_SUITE( SchItemLocking )


BOOST_AUTO_TEST_CASE( SchematicRoundTrip )
{
    SETTINGS_MANAGER           settings;
    std::unique_ptr<SCHEMATIC> schematic;
    KI_TEST::LoadSchematic( settings, "api_kitchen_sink", schematic );

    KI_TEST::SCOPED_TEMP_DIR temp( "sch-lock" );
    wxString                 file = temp.ChildPathStr( "locking.kicad_sch" );
    SCH_IO_KICAD_SEXPR       io;
    SCH_SHEET*               sheet = schematic->GetTopLevelSheet();
    std::set<KIID>           expected;

    // This fixture includes images, a sheet, a table, a group, a rule area, labels,
    // all the basic geometric primitives, symbols and electrical connections.
    for( SCH_ITEM* item : sheet->GetScreen()->Items() )
    {
        BOOST_REQUIRE_MESSAGE( item->IsLockable(), item->GetClass().ToStdString() );
        item->SetLocked( false );
        expected.insert( item->m_Uuid );
    }

    BOOST_REQUIRE_GT( expected.size(), 60 );
    io.SaveSchematicFile( file, sheet, schematic.get() );

    wxFFile  input( file, "rb" );
    wxString contents;
    BOOST_REQUIRE( input.ReadAll( &contents ) );
    input.Close();
    BOOST_CHECK( !contents.Contains( "(locked " ) );

    for( SCH_ITEM* item : sheet->GetScreen()->Items() )
        item->SetLocked( true );

    for( SCH_ITEM* item : sheet->GetScreen()->Items().OfType( SCH_SHEET_T ) )
    {
        auto* child = static_cast<SCH_SHEET*>( item );
        BOOST_REQUIRE( child->GetScreen() );

        for( SCH_ITEM* wire : child->GetScreen()->Items().OfType( SCH_LINE_T ) )
            wire->SetLocked( true );

        io.SaveSchematicFile( temp.ChildPathStr( child->GetFileName() ), child, schematic.get() );
    }

    io.SaveSchematicFile( file, sheet, schematic.get() );
    BOOST_REQUIRE( input.Open( file, "rb" ) );
    BOOST_REQUIRE( input.ReadAll( &contents ) );
    input.Close();
    BOOST_CHECK( contents.Contains( "(locked yes)" ) );

    std::unique_ptr<SCH_SHEET> loaded( io.LoadSchematicFile( file, schematic.get() ) );
    BOOST_REQUIRE( loaded && loaded->GetScreen() );

    size_t childWires = 0;

    for( SCH_ITEM* item : loaded->GetScreen()->Items() )
    {
        BOOST_CHECK_MESSAGE( item->IsLockedLocally(), item->GetClass().ToStdString() );
        BOOST_CHECK_EQUAL( expected.erase( item->m_Uuid ), 1 );

        if( auto* child = dynamic_cast<SCH_SHEET*>( item ) )
        {
            BOOST_REQUIRE( child->GetScreen() );

            for( SCH_ITEM* wire : child->GetScreen()->Items().OfType( SCH_LINE_T ) )
            {
                BOOST_CHECK( wire->IsLockedLocally() );
                ++childWires;
            }
        }

        if( auto* table = dynamic_cast<SCH_TABLE*>( item ) )
        {
            SCH_TABLECELL* cell = table->GetCell( 0, 0 );
            BOOST_REQUIRE( cell );
            BOOST_CHECK( cell->IsLocked() && !cell->IsLockable() );
            table->SetLocked( false );
            BOOST_CHECK( !cell->IsLocked() );
        }
    }

    BOOST_CHECK( expected.empty() );
    BOOST_CHECK_GT( childWires, 0 );
}


BOOST_AUTO_TEST_CASE( FilterColoredBoxBeforeClarification )
{
    SETTINGS_MANAGER           settings;
    std::unique_ptr<SCHEMATIC> schematic;
    KI_TEST::LoadSchematic( settings, "netlists/multinetclasses/multinetclasses", schematic );
    SCH_SCREEN* screen = schematic->GetCurrentScreen();
    SCH_SYMBOL* symbol = nullptr;

    for( SCH_ITEM* item : screen->Items().OfType( SCH_SYMBOL_T ) )
    {
        auto* candidate = static_cast<SCH_SYMBOL*>( item );

        if( candidate->GetRef( &schematic->CurrentSheet() ) == "R1" )
        {
            symbol = candidate;
            break;
        }
    }

    BOOST_REQUIRE( symbol );
    VECTOR2I   at = symbol->GetBodyBoundingBox().Centre();
    SCH_SHAPE* box = new SCH_SHAPE( SHAPE_T::RECTANGLE );
    box->SetStart( at - VECTOR2I( schIUScale.mmToIU( 11 ), schIUScale.mmToIU( 9 ) ) );
    box->SetEnd( at + VECTOR2I( schIUScale.mmToIU( 11 ), schIUScale.mmToIU( 4.5 ) ) );
    box->SetFillMode( FILL_T::FILLED_WITH_COLOR );
    box->SetFillColor( KIGFX::COLOR4D( 0.2, 0.6, 0.9, 0.5 ) );
    box->SetLocked( true );
    screen->Append( box );

    // Exercise the same hit test after a save/reload, including color and lock state.
    KI_TEST::SCOPED_TEMP_DIR temp( "sch-lock-selection" );
    wxString                 file = temp.ChildPathStr( "Selection.kicad_sch" );
    SCH_IO_KICAD_SEXPR       io;
    io.SaveSchematicFile( file, schematic->GetTopLevelSheet(), schematic.get() );
    std::unique_ptr<SCH_SHEET> loaded( io.LoadSchematicFile( file, schematic.get() ) );
    BOOST_REQUIRE( loaded && loaded->GetScreen() );
    screen = loaded->GetScreen();
    screen->UpdateLocalLibSymbolLinks();
    box = nullptr;
    symbol = nullptr;

    for( SCH_ITEM* item : screen->Items() )
    {
        if( item->Type() == SCH_SHAPE_T )
            box = static_cast<SCH_SHAPE*>( item );
        else if( item->Type() == SCH_SYMBOL_T && item->HitTest( at, 0 ) )
            symbol = static_cast<SCH_SYMBOL*>( item );
    }

    BOOST_REQUIRE( symbol && box && box->IsLocked() );
    BOOST_CHECK( box->GetFillMode() == FILL_T::FILLED_WITH_COLOR );

    SCH_SELECTION_TOOL tool;
    BOOST_CHECK( !tool.GetFilter().lockedItems );

    for( bool includeLocked : { false, true } )
    {
        tool.GetFilter().lockedItems = includeLocked;

        SCH_COLLECTOR hits;
        hits.Collect( screen, { SCH_SHAPE_T, SCH_SYMBOL_T }, at );
        BOOST_REQUIRE( hits.HasItem( box ) && hits.HasItem( symbol ) );
        tool.FilterCollectedItems( hits );
        BOOST_CHECK_EQUAL( hits.GetCount(), includeLocked ? 2 : 1 );
        BOOST_CHECK( hits.HasItem( symbol ) );
        BOOST_CHECK_EQUAL( hits.HasItem( box ), includeLocked );

        BOX2I area = box->GetBoundingBox();
        area.Inflate( 1000 );
        SCH_COLLECTOR window;

        for( SCH_ITEM* item : screen->Items().Overlapping( area ) )
        {
            if( ( item == symbol || item == box ) && item->HitTest( area, true, 0 ) )
                window.Append( item );
        }

        tool.FilterCollectedItems( window );
        BOOST_CHECK( window.HasItem( symbol ) );
        BOOST_CHECK_EQUAL( window.HasItem( box ), includeLocked );
    }
}


BOOST_AUTO_TEST_CASE( LockActionsUndoRedo )
{
    TOOL_MANAGER  manager;
    SCH_SHAPE     box( SHAPE_T::RECTANGLE );
    SCH_TEXT      text;
    SCH_SELECTION selection;
    selection.Add( &box );
    selection.Add( &text );

    auto apply = [&]( TOOL_ACTION& aAction, bool aLocked )
    {
        const bool before = box.IsLocked();
        SCH_COMMIT commit( &manager );
        SCH_EDIT_TOOL::ApplyLockAction( aAction.MakeEvent(), selection, commit, nullptr );
        BOOST_CHECK_EQUAL( box.IsLocked(), aLocked );
        BOOST_CHECK_EQUAL( text.IsLocked(), aLocked );

        auto originals = commit.StagedOriginals();
        BOOST_REQUIRE_EQUAL( originals.size(), 2 );

        // Use the actual before-images and the same swap as schematic undo and redo.
        for( bool state : { before, aLocked } )
        {
            for( const auto& [item, image] : originals )
            {
                BOOST_REQUIRE( image );
                static_cast<SCH_ITEM*>( item )->SwapItemData( static_cast<SCH_ITEM*>( image ) );
                BOOST_CHECK_EQUAL( item->IsLocked(), state );
            }
        }
    };

    apply( SCH_ACTIONS::lock, true );
    apply( SCH_ACTIONS::unlock, false );
    apply( SCH_ACTIONS::toggleLock, true );
    apply( SCH_ACTIONS::toggleLock, false );

    text.SetLocked( true );
    SCH_COMMIT mixed( &manager );
    SCH_EDIT_TOOL::ApplyLockAction( SCH_ACTIONS::toggleLock.MakeEvent(), selection, mixed, nullptr );
    BOOST_CHECK( !text.IsLocked() && !box.IsLocked() );
    BOOST_CHECK_EQUAL( mixed.StagedOriginals().size(), 1 );
}


BOOST_AUTO_TEST_CASE( MoveDragDeleteRespectLocks )
{
    SCH_SELECTION_TOOL tool;
    SCH_SHAPE          box( SHAPE_T::RECTANGLE );
    SCH_LINE           wire( VECTOR2I(), LAYER_WIRE );
    SCH_GROUP          group;
    group.AddItem( &box );
    tool.GetFilter().lockedItems = true;
    tool.GetSelection().Add( &wire );
    tool.GetSelection().Add( &group );
    BOOST_CHECK( tool.CheckEditLocks() );

    box.SetLocked( true );
    BOOST_CHECK( !tool.CheckEditLocks() );
    BOOST_CHECK_EQUAL( tool.GetSelection().Size(), 2 );
    box.SetLocked( false );
    group.SetLocked( true );
    BOOST_CHECK( box.IsLocked() && !box.IsLockedLocally() );
    BOOST_CHECK( !tool.CheckEditLocks() );
    group.SetLocked( false );
    wire.SetLocked( true );
    BOOST_CHECK( !tool.CheckEditLocks() );
    wire.SetFlags( IS_NEW | IS_PASTED );
    BOOST_CHECK( tool.CheckEditLocks() );
    wire.ClearFlags( IS_NEW | IS_PASTED );
    BOOST_CHECK( !tool.CheckEditLocks() );

    std::unique_ptr<SCH_ITEM> duplicate( wire.Duplicate( IGNORE_PARENT_GROUP ) );
    BOOST_CHECK( duplicate->IsLockedLocally() );
    BOOST_CHECK( duplicate->m_Uuid != wire.m_Uuid );
}


BOOST_AUTO_TEST_CASE( CleanupDoesNotConsumeLockedWire )
{
    SETTINGS_MANAGER           settings;
    std::unique_ptr<SCHEMATIC> schematic;
    KI_TEST::LoadSchematic( settings, "issue12505", schematic );
    SCH_SCREEN* screen = schematic->GetCurrentScreen();
    auto* wire = dynamic_cast<SCH_LINE*>(
            screen->GetConnectivityItem( KIID( "8d2c5f9b-5bc9-4d6f-9ddd-e2fce9531195" ) ) );
    auto* other = dynamic_cast<SCH_LINE*>(
            screen->GetConnectivityItem( KIID( "06af46a6-6f60-4f17-95ae-2a85a89f02a6" ) ) );
    BOOST_REQUIRE( wire && other );
    const VECTOR2I start = wire->GetStartPoint();
    const VECTOR2I end = wire->GetEndPoint();
    wire->SetLocked( true );

    TOOL_MANAGER manager;
    manager.SetEnvironment( schematic.get(), nullptr, nullptr, nullptr, nullptr );
    SCH_COMMIT move( &manager );
    move.Modify( other, screen );
    other->Move( start - other->GetStartPoint() );
    screen->Update( other );
    schematic->CleanUp( &move, screen );
    BOOST_REQUIRE( screen->CheckIfOnDrawList( wire ) );
    BOOST_CHECK( wire->IsLocked() );
    BOOST_CHECK( wire->GetStartPoint() == start && wire->GetEndPoint() == end );
    move.Revert();
}


BOOST_AUTO_TEST_CASE( ClipboardPreservesLocalAndInheritedLocks )
{
    SETTINGS_MANAGER           settings;
    std::unique_ptr<SCHEMATIC> schematic;
    KI_TEST::LoadSchematic( settings, "api_kitchen_sink", schematic );
    SCH_SCREEN*   screen = schematic->GetCurrentScreen();
    SCH_SELECTION selection( screen );
    SCH_GROUP*    group = nullptr;

    for( SCH_ITEM* item : screen->Items().OfType( SCH_GROUP_T ) )
        group = static_cast<SCH_GROUP*>( item );

    BOOST_REQUIRE( group && group->GetItems().size() > 1 );
    group->SetLocked( true );
    selection.Add( group );

    for( EDA_ITEM* item : group->GetItems() )
    {
        item->SetLocked( false );
        selection.Add( item );
    }

    ( *group->GetItems().begin() )->SetLocked( true );
    SCH_IO_KICAD_SEXPR io;
    STRING_FORMATTER   output;
    SCH_SHEET_PATH     path = schematic->CurrentSheet();
    io.Format( &selection, &path, *schematic, &output, true );

    SCH_SHEET copy( schematic.get() );
    copy.SetScreen( new SCH_SCREEN( schematic.get() ) );
    std::string        content = output.GetString();
    STRING_LINE_READER reader( content, "Clipboard" );
    io.LoadContent( reader, &copy );

    SCH_GROUP* pasted = nullptr;

    for( SCH_ITEM* item : copy.GetScreen()->Items().OfType( SCH_GROUP_T ) )
        pasted = static_cast<SCH_GROUP*>( item );

    BOOST_REQUIRE( pasted && pasted->IsLocked() );
    BOOST_CHECK_EQUAL( pasted->GetItems().size(), group->GetItems().size() );
    pasted->SetLocked( false );
    size_t locked = 0;

    for( EDA_ITEM* item : pasted->GetItems() )
        locked += item->IsLocked();

    BOOST_CHECK_EQUAL( locked, 1 );
}


BOOST_AUTO_TEST_SUITE_END()
