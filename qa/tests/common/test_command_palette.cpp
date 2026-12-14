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

#include <boost/test/unit_test.hpp>

#include <string>
#include <vector>

#include <wx/crt.h>

#include <tool/command_palette_model.h>

namespace
{
COMMAND_PALETTE_ENTRY entry( const std::string& aId, const wxString& aLabel,
                             const wxString& aCategory = wxEmptyString,
                             const wxString& aDetail = wxEmptyString,
                             const wxString& aHotkey = wxEmptyString, bool aEnabled = true )
{
    COMMAND_PALETTE_ENTRY e;
    e.id = aId;
    e.label = aLabel;
    e.category = aCategory;
    e.detail = aDetail;
    e.hotkey = aHotkey;
    e.enabled = aEnabled;
    return e;
}


COMMAND_PALETTE_MODEL boardModel()
{
    COMMAND_PALETTE_MODEL model;

    model.SetEntries( {
            entry( "route.single", wxS( "Route Single Track" ), wxS( "Interactive Router" ),
                   wxS( "Route tracks" ), wxS( "X" ) ),
            entry( "route.diff", wxS( "Route Differential Pair" ), wxS( "Interactive Router" ),
                   wxS( "Route a pair of tracks" ), wxS( "6" ) ),
            entry( "zone.fill", wxS( "Fill All Zones" ), wxS( "Zone Filler" ),
                   wxS( "Update copper pours" ), wxS( "B" ) ),
            entry( "zone.unfill", wxS( "Unfill All Zones" ), wxS( "Zone Filler" ) ),
            entry( "edit.flip", wxS( "Change Side / Flip" ), wxS( "Edit" ),
                   wxS( "Flips selected item(s) to opposite side of board" ), wxS( "F" ) ),
            entry( "view.3d", wxS( "3D Viewer" ), wxS( "Control" ),
                   wxS( "Show 3D viewer window" ), wxS( "Alt+3" ) ),
            entry( "drc.run", wxS( "Design Rules Checker" ), wxS( "DRC Tool" ),
                   wxS( "Show the design rules checker window" ) ),
            entry( "edit.rotate", wxS( "Rotate Clockwise" ), wxS( "Edit" ) ),
            entry( "file.restore", wxS( "Revert" ), wxS( "Control" ) ),
    } );

    return model;
}


std::string top( const COMMAND_PALETTE_MODEL& aModel, const wxString& aQuery )
{
    std::vector<COMMAND_PALETTE_MATCH> matches = aModel.Filter( aQuery );

    return matches.empty() ? std::string() : aModel.Entries()[matches.front().entry].id;
}


bool contains( const COMMAND_PALETTE_MODEL& aModel, const wxString& aQuery, const std::string& aId )
{
    for( const COMMAND_PALETTE_MATCH& m : aModel.Filter( aQuery ) )
    {
        if( aModel.Entries()[m.entry].id == aId )
            return true;
    }

    return false;
}
} // namespace


BOOST_AUTO_TEST_SUITE( CommandPalette )


BOOST_AUTO_TEST_CASE( FuzzyScore_NeedsCharactersInOrder )
{
    BOOST_CHECK_GT( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "rst" ), wxS( "Route Single Track" ) ), 0 );
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "kts" ), wxS( "Route Single Track" ) ), 0 );
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "xyz" ), wxS( "Route Single Track" ) ), 0 );
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxEmptyString, wxS( "Route" ) ), 0 );
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "longer" ), wxS( "long" ) ), 0 );
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "a" ), wxEmptyString ), 0 );
}


BOOST_AUTO_TEST_CASE( FuzzyScore_IgnoresCase )
{
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "ROUTE" ), wxS( "route single" ) ),
                       COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "route" ), wxS( "Route Single" ) ) );
}


BOOST_AUTO_TEST_CASE( FuzzyScore_PrefersPrefixThenWordStartsThenRuns )
{
    auto score = []( const wchar_t* aQuery, const wchar_t* aCandidate )
                 {
                     return COMMAND_PALETTE_MODEL::FuzzyScore( aQuery, aCandidate );
                 };

    // The start of the label beats the start of a later word
    BOOST_CHECK_GT( score( L"fill", L"Fill All Zones" ), score( L"fill", L"Zone Fill" ) );

    // The start of a word beats the middle of one
    BOOST_CHECK_GT( score( L"fill", L"Zone Fill" ), score( L"fill", L"Unfill Zones" ) );

    // Initials beat letters scattered inside words
    BOOST_CHECK_GT( score( L"rst", L"Route Single Track" ), score( L"rst", L"Crosstalk" ) );

    // An unbroken run beats the same letters apart
    BOOST_CHECK_GT( score( L"zone", L"Zones" ), score( L"zone", L"Zoom to Net" ) );
}


BOOST_AUTO_TEST_CASE( FuzzyScore_InitialsFromTheFirstWordWin )
{
    auto score = []( const wchar_t* aQuery, const wchar_t* aCandidate )
                 {
                     return COMMAND_PALETTE_MODEL::FuzzyScore( aQuery, aCandidate );
                 };

    // Seen in the board editor: "rst" put Ratsnest Mode first, by the "-st" run in "3-state"
    BOOST_CHECK_GT( score( L"rst", L"Route Single Track" ), score( L"rst", L"Ratsnest Mode (3-state)" ) );

    // Initials that do not begin with the label's first word are not that abbreviation
    BOOST_CHECK_GT( score( L"rst", L"Route Single Track" ),
                    score( L"rst", L"Show relative skew of diff pair tracks" ) );

    BOOST_CHECK_GT( score( L"rdp", L"Route Differential Pair" ), score( L"rdp", L"Redraw Pads" ) );

    // The emphasis follows the initials
    std::vector<int> pos;
    std::vector<int> initials = { 0, 5, 18 };

    BOOST_REQUIRE_GT( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "fat" ), wxS( "Flip All Selected Tracks" ), &pos ),
                      0 );
    BOOST_CHECK_EQUAL_COLLECTIONS( pos.begin(), pos.end(), initials.begin(), initials.end() );

    // A whole word typed out still beats its own initials elsewhere
    BOOST_CHECK_GT( score( L"zone", L"Zones" ), score( L"zone", L"Zoom Out Net Edges" ) );
}


BOOST_AUTO_TEST_CASE( FuzzyScore_ReportsMatchedPositions )
{
    std::vector<int> pos;

    BOOST_REQUIRE_GT( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "rst" ), wxS( "Route Single Track" ), &pos ), 0 );

    std::vector<int> initials = { 0, 6, 13 };
    BOOST_CHECK_EQUAL_COLLECTIONS( pos.begin(), pos.end(), initials.begin(), initials.end() );

    BOOST_REQUIRE_GT( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "zones" ), wxS( "Fill All Zones" ), &pos ), 0 );

    std::vector<int> run = { 9, 10, 11, 12, 13 };
    BOOST_CHECK_EQUAL_COLLECTIONS( pos.begin(), pos.end(), run.begin(), run.end() );

    // Positions are always strictly increasing and name the query's letters
    const wxString label = wxS( "Change Side / Flip" );

    BOOST_REQUIRE_GT( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "csf" ), label, &pos ), 0 );
    BOOST_REQUIRE_EQUAL( pos.size(), 3u );

    for( size_t i = 0; i < pos.size(); ++i )
    {
        BOOST_CHECK( wxTolower( label[pos[i]] ) == wxString( wxS( "csf" ) )[i] );

        if( i > 0 )
            BOOST_CHECK_GT( pos[i], pos[i - 1] );
    }

    // No match leaves nothing behind
    BOOST_CHECK_EQUAL( COMMAND_PALETTE_MODEL::FuzzyScore( wxS( "q" ), label, &pos ), 0 );
    BOOST_CHECK( pos.empty() );
}


BOOST_AUTO_TEST_CASE( Filter_FindsByAbbreviation )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    BOOST_CHECK_EQUAL( top( model, wxS( "rst" ) ), "route.single" );
    BOOST_CHECK_EQUAL( top( model, wxS( "drc" ) ), "drc.run" );
    BOOST_CHECK_EQUAL( top( model, wxS( "rdp" ) ), "route.diff" );
    BOOST_CHECK_EQUAL( top( model, wxS( "fill" ) ), "zone.fill" );
    BOOST_CHECK_EQUAL( top( model, wxS( "unf" ) ), "zone.unfill" );
    BOOST_CHECK_EQUAL( top( model, wxS( "3d" ) ), "view.3d" );
    BOOST_CHECK_EQUAL( top( model, wxS( "flip" ) ), "edit.flip" );
    BOOST_CHECK( model.Filter( wxS( "qqq" ) ).empty() );
}


BOOST_AUTO_TEST_CASE( Filter_EveryWordMustFit )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    // Words in any order
    BOOST_CHECK_EQUAL( top( model, wxS( "zones fill" ) ), "zone.fill" );
    BOOST_CHECK_EQUAL( top( model, wxS( "pair route" ) ), "route.diff" );

    // A word nothing has rules the entry out
    BOOST_CHECK( model.Filter( wxS( "route banana" ) ).empty() );

    // Extra blanks do not matter
    BOOST_CHECK_EQUAL( top( model, wxS( "   zones    fill  " ) ), "zone.fill" );
}


BOOST_AUTO_TEST_CASE( Filter_SearchesCategoryDetailAndHotkey )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    // Category: both router commands, and nothing else that merely has the letters
    BOOST_CHECK( contains( model, wxS( "router" ), "route.single" ) );
    BOOST_CHECK( contains( model, wxS( "router" ), "route.diff" ) );

    // Description words find a command whose name does not have them
    BOOST_CHECK_EQUAL( top( model, wxS( "pours" ) ), "zone.fill" );
    BOOST_CHECK_EQUAL( top( model, wxS( "opposite" ) ), "edit.flip" );

    // ...but only from the start of a word of the description
    BOOST_CHECK( !contains( model, wxS( "pposite" ), "edit.flip" ) );

    // A hotkey typed whole finds its command
    BOOST_CHECK( contains( model, wxS( "alt+3" ), "view.3d" ) );

    // A fit in the name outranks a fit in the description only
    std::vector<COMMAND_PALETTE_MATCH> matches = model.Filter( wxS( "design" ) );

    BOOST_REQUIRE( !matches.empty() );
    BOOST_CHECK_EQUAL( model.Entries()[matches.front().entry].id, "drc.run" );
}


BOOST_AUTO_TEST_CASE( Filter_EmptyQueryListsEverythingRecentFirst )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    std::vector<COMMAND_PALETTE_MATCH> all = model.Filter( wxEmptyString );

    BOOST_REQUIRE_EQUAL( all.size(), model.Entries().size() );

    // Alphabetical when nothing was run yet
    for( size_t i = 1; i < all.size(); ++i )
    {
        BOOST_CHECK_LE( model.Entries()[all[i - 1].entry].label.CmpNoCase(
                                model.Entries()[all[i].entry].label ), 0 );
    }

    model.NoteUsed( "zone.fill" );
    model.NoteUsed( "edit.rotate" );

    all = model.Filter( wxS( "   " ) );

    BOOST_REQUIRE_EQUAL( all.size(), model.Entries().size() );
    BOOST_CHECK_EQUAL( model.Entries()[all[0].entry].id, "edit.rotate" );
    BOOST_CHECK_EQUAL( model.Entries()[all[1].entry].id, "zone.fill" );
    BOOST_CHECK_EQUAL( model.Entries()[all[2].entry].id, "view.3d" );
}


BOOST_AUTO_TEST_CASE( Filter_RecentCommandWinsAmongCloseFits )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    // "ro" begins both; the shorter label comes first by default
    BOOST_CHECK_EQUAL( top( model, wxS( "ro" ) ), "edit.rotate" );

    model.NoteUsed( "route.diff" );
    BOOST_CHECK_EQUAL( top( model, wxS( "ro" ) ), "route.diff" );

    // But recency does not beat a clearly better fit
    BOOST_CHECK_EQUAL( top( model, wxS( "rotate" ) ), "edit.rotate" );
}


BOOST_AUTO_TEST_CASE( Filter_EnabledBeforeDisabledOnATie )
{
    COMMAND_PALETTE_MODEL model;

    model.SetEntries( {
            entry( "a.off", wxS( "Lock" ), wxS( "Edit" ), wxEmptyString, wxEmptyString, false ),
            entry( "a.on", wxS( "Lock" ), wxS( "Edit" ) ),
    } );

    std::vector<COMMAND_PALETTE_MATCH> matches = model.Filter( wxS( "lock" ) );

    BOOST_REQUIRE_EQUAL( matches.size(), 2u );
    BOOST_CHECK_EQUAL( model.Entries()[matches[0].entry].id, "a.on" );
    BOOST_CHECK_EQUAL( model.Entries()[matches[1].entry].id, "a.off" );
}


BOOST_AUTO_TEST_CASE( Filter_PositionsOnlyNameTheLabel )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    // "router" fits the category, "single" the label: only the label's letters are emphasised
    std::vector<COMMAND_PALETTE_MATCH> matches = model.Filter( wxS( "router single" ) );

    BOOST_REQUIRE( !matches.empty() );

    const COMMAND_PALETTE_MATCH& first = matches.front();
    const wxString&              label = model.Entries()[first.entry].label;

    BOOST_CHECK_EQUAL( model.Entries()[first.entry].id, "route.single" );
    BOOST_REQUIRE( !first.positions.empty() );

    for( size_t i = 0; i < first.positions.size(); ++i )
    {
        BOOST_CHECK_GE( first.positions[i], 0 );
        BOOST_CHECK_LT( first.positions[i], (int) label.length() );

        if( i > 0 )
            BOOST_CHECK_GT( first.positions[i], first.positions[i - 1] );
    }
}


BOOST_AUTO_TEST_CASE( Recent_KeepsLatestFirstWithoutRepeatsAndBounded )
{
    COMMAND_PALETTE_MODEL model;

    model.NoteUsed( "a" );
    model.NoteUsed( "b" );
    model.NoteUsed( "a" );
    model.NoteUsed( "" );

    std::vector<std::string> expected = { "a", "b" };
    BOOST_CHECK_EQUAL_COLLECTIONS( model.Recent().begin(), model.Recent().end(), expected.begin(),
                                   expected.end() );

    for( int i = 0; i < 100; ++i )
        model.NoteUsed( "cmd" + std::to_string( i ) );

    BOOST_CHECK_EQUAL( model.Recent().size(), COMMAND_PALETTE_MODEL::MAX_RECENT );
    BOOST_CHECK_EQUAL( model.Recent().front(), "cmd99" );

    std::vector<std::string> many( 100, "x" );
    model.SetRecent( many );
    BOOST_CHECK_EQUAL( model.Recent().size(), COMMAND_PALETTE_MODEL::MAX_RECENT );
}


BOOST_AUTO_TEST_CASE( Filter_ScopeCharacterSwitchesToPlaces )
{
    COMMAND_PALETTE_MODEL model = boardModel();

    std::vector<COMMAND_PALETTE_ENTRY> entries = model.Entries();
    const size_t                       commands = entries.size();

    auto place = []( const std::string& aId, const wxString& aLabel, wchar_t aScope,
                     const wxString& aDetail = wxEmptyString )
                 {
                     COMMAND_PALETTE_ENTRY e = entry( aId, aLabel, wxEmptyString, aDetail );
                     e.scope = aScope;
                     return e;
                 };

    entries.push_back( place( "fp.R1", wxS( "R1" ), L'@', wxS( "10k Resistor" ) ) );
    entries.push_back( place( "fp.R10", wxS( "R10" ), L'@', wxS( "4k7" ) ) );
    entries.push_back( place( "fp.U3", wxS( "U3" ), L'@', wxS( "Regulator" ) ) );
    entries.push_back( place( "net.route", wxS( "/ROUTE_EN" ), L'#' ) );
    entries.push_back( place( "net.gnd", wxS( "GND" ), L'#' ) );
    model.SetEntries( entries );

    // Places never mix with the commands
    BOOST_CHECK_EQUAL( model.Filter( wxEmptyString ).size(), commands );
    BOOST_CHECK( !contains( model, wxS( "route" ), "net.route" ) );
    BOOST_CHECK( !contains( model, wxS( "r1" ), "fp.R1" ) );

    // The scope character alone lists that kind, and only that kind
    BOOST_CHECK_EQUAL( model.Filter( wxS( "@" ) ).size(), 3u );
    BOOST_CHECK_EQUAL( model.Filter( wxS( "#" ) ).size(), 2u );

    // The rest of the query ranks within the kind; the exact reference beats the longer one
    BOOST_CHECK_EQUAL( top( model, wxS( "@r1" ) ), "fp.R1" );
    BOOST_CHECK_EQUAL( top( model, wxS( " @ r10" ) ), "fp.R10" );
    BOOST_CHECK_EQUAL( top( model, wxS( "@regulator" ) ), "fp.U3" );
    BOOST_CHECK_EQUAL( top( model, wxS( "#route" ) ), "net.route" );
    BOOST_CHECK( !contains( model, wxS( "#route" ), "route.single" ) );
    BOOST_CHECK( model.Filter( wxS( "@gnd" ) ).empty() );

    wxString rest;

    BOOST_CHECK( model.QueryScope( wxS( "#gnd" ), &rest ) == L'#' );
    BOOST_CHECK( rest == wxS( "gnd" ) );

    // A character no entry claims is ordinary text
    BOOST_CHECK( model.QueryScope( wxS( ":top" ), &rest ) == 0 );
    BOOST_CHECK( rest == wxS( ":top" ) );
    BOOST_CHECK( model.QueryScope( wxEmptyString ) == 0 );
}


BOOST_AUTO_TEST_CASE( Filter_HandlesNonAsciiLabels )
{
    COMMAND_PALETTE_MODEL model;

    model.SetEntries( {
            entry( "de.fill", wxString::FromUTF8( "Alle Zonen f\xC3\xBCllen" ) ),
            // Lower case throughout: case folding beyond ASCII follows the process locale
            entry( "ru.route", wxString::FromUTF8( "\xD1\x82\xD1\x80\xD0\xB0\xD1\x81\xD1\x81\xD0\xB0" ) ),
    } );

    BOOST_CHECK_EQUAL( top( model, wxString::FromUTF8( "f\xC3\xBCll" ) ), "de.fill" );
    BOOST_CHECK_EQUAL( top( model, wxString::FromUTF8( "\xD1\x82\xD1\x80\xD0\xB0" ) ), "ru.route" );
}


BOOST_AUTO_TEST_SUITE_END()
