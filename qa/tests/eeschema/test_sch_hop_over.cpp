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

#include <qa_utils/file_utils.h>
#include <qa_utils/wx_utils/unit_test_utils.h>

#include <algorithm>
#include <gal/gal_display_options.h>
#include <gal/graphics_abstraction_layer.h>
#include <locale_io.h>
#include <sch_bus_entry.h>
#include <sch_junction.h>
#include <sch_line.h>
#include <sch_painter.h>
#include <sch_plotter.h>
#include <sch_screen.h>
#include <schematic.h>
#include <settings/settings_manager.h>
#include <wx/ffile.h>


namespace
{

struct HOP_FIXTURE
{
    HOP_FIXTURE()
    {
        manager.LoadProject( wxEmptyString );
        schematic = std::make_unique<SCHEMATIC>( &manager.Prj() );
        schematic->Reset();
        screen = schematic->GetCurrentScreen();
        schematic->Settings().m_DefaultLineWidth = schIUScale.MilsToIU( 6 );
        schematic->Settings().m_HopOverSizeChoice = 2;
    }

    SCH_LINE* addLine( SCH_LAYER_ID aLayer, VECTOR2I aStart, VECTOR2I aEnd )
    {
        SCH_LINE* line = new SCH_LINE( aStart, aLayer );
        line->SetEndPoint( aEnd );
        line->SetLineWidth( schIUScale.MilsToIU( aLayer == LAYER_BUS ? 20 : 6 ) );
        screen->Append( line );
        return line;
    }

    std::vector<VECTOR3I> shape( const SCH_LINE* aLine )
    {
        return aLine->BuildWireWithHopShape( screen, schematic->Settings().GetHopOverRadius() );
    }

    SETTINGS_MANAGER           manager;
    std::unique_ptr<SCHEMATIC> schematic;
    SCH_SCREEN*                screen;
    const int                  span = schIUScale.MilsToIU( 250 );
};


class HOP_GAL : public KIGFX::GAL
{
public:
    HOP_GAL( KIGFX::GAL_DISPLAY_OPTIONS& aOptions ) : GAL( aOptions ) {}

    void DrawLine( const VECTOR2D& aStart, const VECTOR2D& aEnd ) override
    {
        BOOST_CHECK( aStart != aEnd );
    }

    void DrawArc( const VECTOR2D&, double aRadius, const EDA_ANGLE&, const EDA_ANGLE& aAngle ) override
    {
        BOOST_CHECK_CLOSE( std::abs( aAngle.AsDegrees() ), 180.0, 0.01 );
        radii.push_back( KiROUND( aRadius ) );
    }

    std::vector<int> radii;
};

} // namespace


BOOST_FIXTURE_TEST_SUITE( SchematicHopOver, HOP_FIXTURE )


BOOST_AUTO_TEST_CASE( CanvasAndSvgUseTheSameCrossings )
{
    LOCALE_IO                  locale;
    KIGFX::GAL_DISPLAY_OPTIONS options;
    HOP_GAL                    gal( options );
    KIGFX::SCH_PAINTER         painter( &gal );
    KI_TEST::SCOPED_TEMP_DIR   dir( "sch-hop-over" );

    painter.SetSchematic( schematic.get() );
    painter.GetSettings()->LoadColors( GetColorSettings( wxEmptyString ) );

    // Wire/wire, bus/bus and both mixed orientations. Reverse the horizontal buses.
    for( int i = 0; i < 4; ++i )
    {
        int x = ( 4 + 3 * i ) * span;
        int y = 4 * span;
        int dx = i % 2 ? -span : span;

        addLine( i % 2 ? LAYER_BUS : LAYER_WIRE, { x - dx, y }, { x + dx, y } );
        addLine( i == 1 || i == 2 ? LAYER_BUS : LAYER_WIRE, { x, y - span }, { x, y + span } );
    }

    auto draw = [&]()
    {
        gal.radii.clear();

        for( SCH_ITEM* item : screen->Items() )
            painter.Draw( item, item->GetLayer() );

        std::sort( gal.radii.begin(), gal.radii.end() );
    };

    auto plot = [&]( const wxString& aName, bool aEnabled, int aExpectedArcs )
    {
        SCH_PLOT_OPTS opts;
        opts.m_plotDrawingSheet = false;
        opts.m_useBackgroundColor = false;
        opts.m_plotHopOver = aEnabled;
        opts.m_outputFile = dir.ChildPathStr( aName );

        SCH_PLOTTER plotter( schematic.get() );
        plotter.Plot( PLOT_FORMAT::SVG, opts, painter.GetSettings(), nullptr );

        wxFFile  file( opts.m_outputFile );
        wxString svg;
        BOOST_REQUIRE( file.IsOpened() && file.ReadAll( &svg ) );
        BOOST_REQUIRE( svg.Contains( wxS( "<path" ) ) );
        // SVG uses millimetres. Check the same radii seen by GAL, including the two mixed pairs.
        if( aExpectedArcs )
        {
            for( int radius : gal.radii )
            {
                wxString arc = wxString::Format( wxS( " A%.4f " ), schIUScale.IUTomm( radius ) );
                BOOST_CHECK_MESSAGE( svg.Contains( arc ), "Missing SVG arc " << arc );
            }
        }

        // Each hop splits one straight path into two and adds a single arc.
        BOOST_CHECK_EQUAL( svg.Replace( wxS( "<path " ), wxS( "" ) ), 8 + 2 * aExpectedArcs );
        BOOST_CHECK_EQUAL( svg.Replace( wxS( " A" ), wxS( "" ) ), aExpectedArcs );
    };

    draw();
    BOOST_REQUIRE_EQUAL( gal.radii.size(), 4u );
    BOOST_CHECK_EQUAL( gal.radii[0], schIUScale.MilsToIU( 24 ) );
    BOOST_CHECK_EQUAL( gal.radii[1], schIUScale.MilsToIU( 37 ) );
    BOOST_CHECK_EQUAL( gal.radii[2], gal.radii[1] );
    BOOST_CHECK_EQUAL( gal.radii[3], schIUScale.MilsToIU( 44 ) );
    plot( "on.svg", true, 4 );
    plot( "plot-disabled.svg", false, 0 );

    schematic->Settings().m_HopOverSizeChoice = 0;
    draw();
    BOOST_CHECK( gal.radii.empty() );
    plot( "off.svg", true, 0 );
}


BOOST_AUTO_TEST_CASE( BusConnectionsBlockHopsOnUnsplitSegments )
{
    for( int i = 1; i <= 3; ++i )
    {
        VECTOR2I  p( 4 * i * span, 0 );
        SCH_LINE* bus = addLine( LAYER_BUS, p - VECTOR2I( span, 0 ), p + VECTOR2I( span, 0 ) );
        SCH_LINE* other = addLine( i == 2 ? LAYER_WIRE : LAYER_BUS,
                                   p - VECTOR2I( 0, span ), p + VECTOR2I( 0, span ) );

        BOOST_REQUIRE_EQUAL( shape( bus ).size(), 7u );
        BOOST_CHECK_EQUAL( shape( other ).size(), 2u );

        if( i == 1 )
            screen->Append( new SCH_JUNCTION( p ) );
        else if( i == 2 )
            screen->Append( new SCH_BUS_WIRE_ENTRY( p ) );
        else
        {
            auto* entry = new SCH_BUS_BUS_ENTRY();
            entry->Move( p - entry->GetEnd() );
            screen->Append( entry );
        }

        BOOST_CHECK_EQUAL( shape( bus ).size(), 2u );
    }
}


BOOST_AUTO_TEST_CASE( EndpointsOverlapsAndGraphicsStayStraight )
{
    SCH_LINE* bus = addLine( LAYER_BUS, { 0, 0 }, { 4 * span, 0 } );
    addLine( LAYER_BUS, { 0, 0 }, { 0, span } );
    addLine( LAYER_WIRE, { span, 0 }, { span, span } );
    addLine( LAYER_BUS, { 2 * span, 0 }, { 5 * span, 0 } );
    addLine( LAYER_NOTES, { 3 * span, -span }, { 3 * span, span } );

    BOOST_CHECK_EQUAL( shape( bus ).size(), 2u );
}


BOOST_AUTO_TEST_CASE( DiagonalTieAndReversedEndpoints )
{
    SCH_LINE* bus = addLine( LAYER_BUS, { -span, span }, { span, -span } );
    SCH_LINE* wire = addLine( LAYER_WIRE, { -span, -span }, { span, span } );
    auto      forward = shape( bus );

    BOOST_REQUIRE_EQUAL( forward.size(), 7u );
    BOOST_CHECK_EQUAL( shape( wire ).size(), 2u );
    bus->SetStartPoint( { span, -span } );
    bus->SetEndPoint( { -span, span } );
    auto reverse = shape( bus );

    BOOST_REQUIRE_EQUAL( reverse.size(), 7u );
    BOOST_CHECK( forward[3] == reverse[3] );
    BOOST_CHECK( forward[2] == reverse[4] );
}


BOOST_AUTO_TEST_CASE( CloselySpacedCrossingsDoNotDoubleBack )
{
    int       gap = schIUScale.MilsToIU( 60 );
    SCH_LINE* bus = addLine( LAYER_BUS, { -span, 0 }, { span, 0 } );

    addLine( LAYER_BUS, { 0, -span }, { 0, span } );
    addLine( LAYER_WIRE, { gap, -span }, { gap, span } );
    addLine( LAYER_WIRE, { 0, -span }, { 0, span } );

    auto points = shape( bus );
    BOOST_REQUIRE_EQUAL( points.size(), 10u );

    for( size_t i = 1; i < points.size(); ++i )
        BOOST_CHECK_LE( points[i - 1].x, points[i].x );

    BOOST_CHECK_EQUAL( points[3].y, -gap / 2 );
    BOOST_CHECK_EQUAL( points[6].y, -gap / 2 );
}


BOOST_AUTO_TEST_SUITE_END()
