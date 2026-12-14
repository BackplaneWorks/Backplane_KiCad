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

#include <qa_utils/wx_utils/unit_test_utils.h>
#include <schematic_utils/schematic_file_util.h>

#include <set>
#include <schematic.h>
#include <settings/settings_manager.h>
#include <tools/sch_command_palette.h>
#include <widgets/command_palette.h>


BOOST_AUTO_TEST_SUITE( SchCommandPalette )


BOOST_AUTO_TEST_CASE( SharedSheetInstancesHaveDistinctDestinations )
{
    SETTINGS_MANAGER           settings;
    std::unique_ptr<SCHEMATIC> schematic;
    KI_TEST::LoadSchematic( settings, "netlists/complex_hierarchy/complex_hierarchy", schematic );
    BOOST_REQUIRE( schematic );

    std::vector<COMMAND_PALETTE_ITEM> items;
    SCH_COMMAND_PALETTE::CollectPlaces( *schematic, nullptr, items );

    std::set<std::string>              ids;
    std::vector<COMMAND_PALETTE_ENTRY> entries;
    size_t                             sheets = 0;

    for( const auto& item : items )
    {
        BOOST_CHECK( !item.run );
        BOOST_CHECK( ids.insert( item.entry.id ).second );
        BOOST_CHECK( !item.entry.label.empty() );
        BOOST_CHECK( !item.entry.label.StartsWith( wxS( "#" ) ) );

        if( item.entry.scope == SCH_COMMAND_PALETTE::SCOPE_SHEET )
            ++sheets;

        entries.push_back( item.entry );
    }

    BOOST_CHECK_EQUAL( sheets, 3 );

    COMMAND_PALETTE_MODEL model;
    model.SetEntries( entries );
    BOOST_CHECK( model.Filter( wxS( "C4" ) ).empty() );

    // The same symbol on the same screen is C4 and C7 in its two instances.
    auto vertical = model.Filter( wxS( "@C4" ) );
    auto horizontal = model.Filter( wxS( "@C7" ) );
    BOOST_REQUIRE( !vertical.empty() && !horizontal.empty() );
    const auto& c4 = model.Entries()[vertical.front().entry];
    const auto& c7 = model.Entries()[horizontal.front().entry];
    BOOST_CHECK_EQUAL( c4.label, wxS( "C4" ) );
    BOOST_CHECK_EQUAL( c7.label, wxS( "C7" ) );
    BOOST_CHECK( c4.detail.Contains( wxS( "ampli_ht_vertical" ) ) );
    BOOST_CHECK( c7.detail.Contains( wxS( "ampli_ht_horizontal" ) ) );
    BOOST_CHECK_NE( c4.id, c7.id );

    auto pages = model.Filter( wxS( ":horizontal" ) );
    BOOST_REQUIRE( !pages.empty() );
    const auto& page = model.Entries()[pages.front().entry];
    BOOST_CHECK( page.scope == SCH_COMMAND_PALETTE::SCOPE_SHEET );
    BOOST_CHECK( page.label.Contains( wxS( "ampli_ht_horizontal" ) ) );
}


BOOST_AUTO_TEST_SUITE_END()
