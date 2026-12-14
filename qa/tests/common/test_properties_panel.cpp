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

#include <qa_utils/wx_utils/unit_test_utils.h>
#include <widgets/properties_panel.h>

BOOST_AUTO_TEST_SUITE( PropertiesPanelFilter )

BOOST_AUTO_TEST_CASE( EmptyOrWhitespaceQueryMatchesEverything )
{
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Width" ), wxS( "Track" ), wxS( "0.25 mm" ),
                                                  wxEmptyString ) );
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Width" ), wxS( "Track" ), wxS( "0.25 mm" ),
                                                  wxS( "   \t  " ) ) );
}

BOOST_AUTO_TEST_CASE( SingleTokenMatchesLabelCategoryOrValueCaseInsensitively )
{
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Track Width" ), wxS( "Geometry" ),
                                                  wxS( "0.25 mm" ), wxS( "wid" ) ) );
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Track Width" ), wxS( "Geometry" ),
                                                  wxS( "0.25 mm" ), wxS( "GEOM" ) ) );
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Net" ), wxS( "Electrical" ),
                                                  wxS( "+3V3_IO" ), wxS( "3v3" ) ) );
    BOOST_CHECK( !PROPERTIES_PANEL::MatchesFilter( wxS( "Track Width" ), wxS( "Geometry" ),
                                                   wxS( "0.25 mm" ), wxS( "layer" ) ) );
}

BOOST_AUTO_TEST_CASE( MultiTokenRequiresAllTokensAcrossFields )
{
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Position X" ), wxS( "Geometry" ),
                                                  wxS( "12.5 mm" ), wxS( "pos x" ) ) );
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Position Y" ), wxS( "Geometry" ),
                                                  wxS( "12.5 mm" ), wxS( "pos y" ) ) );
    BOOST_CHECK( PROPERTIES_PANEL::MatchesFilter( wxS( "Position X" ), wxS( "Geometry" ),
                                                  wxS( "12.5 mm" ), wxS( "geom 12.5" ) ) );
    BOOST_CHECK( !PROPERTIES_PANEL::MatchesFilter( wxS( "Position X" ), wxS( "Geometry" ),
                                                   wxS( "12.5 mm" ), wxS( "pos y" ) ) );
    BOOST_CHECK( !PROPERTIES_PANEL::MatchesFilter( wxS( "Text" ), wxS( "Basic Properties" ),
                                                   wxS( "Hello" ), wxS( "x" ) ) );
}

BOOST_AUTO_TEST_SUITE_END()
