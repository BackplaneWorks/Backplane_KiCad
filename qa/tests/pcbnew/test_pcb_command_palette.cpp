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

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <algorithm>
#include <set>

#include <board.h>
#include <footprint.h>
#include <lset.h>
#include <netinfo.h>
#include <tool/command_palette_model.h>
#include <tools/pcb_command_palette.h>
#include <widgets/command_palette.h>

namespace
{
struct PALETTE_BOARD
{
    PALETTE_BOARD()
    {
        board.SetCopperLayerCount( 4 );
        board.SetLayerName( In1_Cu, wxS( "GND_PLANE" ) );

        addFootprint( wxS( "U3" ), wxS( "LM1117" ), wxS( "Package_TO_SOT_SMD:SOT-223" ) );
        addFootprint( wxS( "R1" ), wxS( "10k" ), wxS( "Resistor_SMD:R_0402" ) );
        addFootprint( wxS( "R10" ), wxS( "4k7" ), wxS( "Resistor_SMD:R_0402" ) );
        addFootprint( wxEmptyString, wxS( "Logo" ), wxS( "Art:Logo" ) );

        board.Add( new NETINFO_ITEM( &board, wxS( "GND" ), 1 ) );
        board.Add( new NETINFO_ITEM( &board, wxS( "/USB_D+" ), 2 ) );
        board.Add( new NETINFO_ITEM( &board, wxS( "unconnected-(U3-Pad4)" ), 3 ) );

        PCB_COMMAND_PALETTE::CollectPlaces( &board, nullptr, items );

        std::vector<COMMAND_PALETTE_ENTRY> entries;

        for( const COMMAND_PALETTE_ITEM& item : items )
            entries.push_back( item.entry );

        model.SetEntries( entries );
    }

    void addFootprint( const wxString& aRef, const wxString& aValue, const wxString& aFpid )
    {
        FOOTPRINT* footprint = new FOOTPRINT( &board );

        footprint->SetReference( aRef );
        footprint->SetValue( aValue );
        footprint->SetFPIDAsString( aFpid );
        board.Add( footprint );
    }

    std::vector<wxString> labels( wchar_t aScope ) const
    {
        std::vector<wxString> out;

        for( const COMMAND_PALETTE_ITEM& item : items )
        {
            if( item.entry.scope == aScope )
                out.push_back( item.entry.label );
        }

        return out;
    }

    wxString top( const wxString& aQuery ) const
    {
        std::vector<COMMAND_PALETTE_MATCH> matches = model.Filter( aQuery );

        return matches.empty() ? wxString() : model.Entries()[matches.front().entry].label;
    }

    BOARD                             board;
    std::vector<COMMAND_PALETTE_ITEM> items;
    COMMAND_PALETTE_MODEL             model;
};


bool has( const std::vector<wxString>& aList, const wxString& aWhat )
{
    return std::find( aList.begin(), aList.end(), aWhat ) != aList.end();
}
} // namespace


BOOST_FIXTURE_TEST_SUITE( PcbCommandPalette, PALETTE_BOARD )


BOOST_AUTO_TEST_CASE( ListsFootprintsWithAReference )
{
    std::vector<wxString> footprints = labels( PCB_COMMAND_PALETTE::SCOPE_FOOTPRINT );

    BOOST_CHECK_EQUAL( footprints.size(), 3u );
    BOOST_CHECK( has( footprints, wxS( "U3" ) ) );
    BOOST_CHECK( has( footprints, wxS( "R1" ) ) );
    BOOST_CHECK( has( footprints, wxS( "R10" ) ) );
}


BOOST_AUTO_TEST_CASE( ListsNamedNetsOnly )
{
    std::vector<wxString> nets = labels( PCB_COMMAND_PALETTE::SCOPE_NET );

    BOOST_CHECK_EQUAL( nets.size(), 2u );
    BOOST_CHECK( has( nets, wxS( "GND" ) ) );
    BOOST_CHECK( has( nets, wxS( "/USB_D+" ) ) );
}


BOOST_AUTO_TEST_CASE( ListsEnabledLayersByTheBoardsNames )
{
    std::vector<wxString> layers = labels( PCB_COMMAND_PALETTE::SCOPE_LAYER );

    BOOST_CHECK( !layers.empty() );
    BOOST_CHECK_LE( layers.size(), board.GetEnabledLayers().count() );
    BOOST_CHECK( has( layers, wxS( "F.Cu" ) ) );
    BOOST_CHECK( has( layers, wxS( "GND_PLANE" ) ) );
    BOOST_CHECK( has( layers, wxS( "B.Cu" ) ) );

    // A four layer board has no In3.Cu to go to
    BOOST_CHECK( !has( layers, wxS( "In3.Cu" ) ) );
}


BOOST_AUTO_TEST_CASE( EveryItemIsScopedAndUniquelyNamed )
{
    std::set<std::string> ids;

    for( const COMMAND_PALETTE_ITEM& item : items )
    {
        BOOST_CHECK( item.entry.scope != 0 );
        BOOST_CHECK( !item.entry.label.empty() );
        BOOST_CHECK( !item.entry.category.empty() );
        BOOST_CHECK_MESSAGE( ids.insert( item.entry.id ).second, "duplicate id " << item.entry.id );

        // Without a frame nothing can be gone to
        BOOST_CHECK( !item.run );
    }
}


BOOST_AUTO_TEST_CASE( PaletteQueriesFindThePlaces )
{
    // Nothing of the board shows among the commands
    BOOST_CHECK( model.Filter( wxEmptyString ).empty() );
    BOOST_CHECK( model.Filter( wxS( "gnd" ) ).empty() );

    BOOST_CHECK( top( wxS( "@r1" ) ) == wxS( "R1" ) );
    BOOST_CHECK( top( wxS( "@r10" ) ) == wxS( "R10" ) );

    // By value and by library footprint name
    BOOST_CHECK( top( wxS( "@lm1117" ) ) == wxS( "U3" ) );
    BOOST_CHECK( top( wxS( "@sot" ) ) == wxS( "U3" ) );

    BOOST_CHECK( top( wxS( "#gnd" ) ) == wxS( "GND" ) );
    BOOST_CHECK( top( wxS( "#usb" ) ) == wxS( "/USB_D+" ) );

    // A renamed layer answers to both its names
    BOOST_CHECK( top( wxS( ":gnd" ) ) == wxS( "GND_PLANE" ) );
    BOOST_CHECK( top( wxS( ":in1" ) ) == wxS( "GND_PLANE" ) );
    BOOST_CHECK( top( wxS( ":b.cu" ) ) == wxS( "B.Cu" ) );
}


BOOST_AUTO_TEST_CASE( NullBoardListsNothing )
{
    std::vector<COMMAND_PALETTE_ITEM> none;

    PCB_COMMAND_PALETTE::CollectPlaces( nullptr, nullptr, none );
    BOOST_CHECK( none.empty() );
}


BOOST_AUTO_TEST_SUITE_END()
