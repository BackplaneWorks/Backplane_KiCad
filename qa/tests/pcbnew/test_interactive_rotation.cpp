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

#include <board.h>
#include <board_commit.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_shape.h>
#include <pcb_text.h>
#include <pcb_track.h>
#include <pcbnew_utils/board_test_utils.h>
#include <tool/tool_manager.h>
#include <tools/interactive_rotation.h>
#include <tools/pcb_selection.h>
#include <zone.h>


namespace
{
struct ROTATION_FIXTURE
{
    BOARD         board;
    TOOL_MANAGER  manager;
    PCB_SELECTION selection;
    const VECTOR2I pivot{ 10000000, 12000000 };

    ROTATION_FIXTURE()
    {
        manager.SetEnvironment( &board, nullptr, nullptr, nullptr, nullptr );
        manager.RegisterTool( new KI_TEST::DUMMY_TOOL() );
    }

    FOOTPRINT* AddFootprint( const VECTOR2I& aPosition, double aAngle )
    {
        FOOTPRINT* fp = new FOOTPRINT( &board );
        fp->SetPosition( aPosition );
        fp->SetOrientation( EDA_ANGLE( aAngle, DEGREES_T ) );
        board.Add( fp );
        selection.Add( fp );
        return fp;
    }

    VECTOR2D Ray( double aDegrees ) const
    {
        const EDA_ANGLE angle( aDegrees, DEGREES_T );
        return VECTOR2D( pivot ) + VECTOR2D( angle.Cos(), -angle.Sin() ) * 5000000.0;
    }
};


void checkAngle( EDA_ANGLE aActual, double aExpected )
{
    BOOST_CHECK_SMALL( ( aActual - EDA_ANGLE( aExpected, DEGREES_T ) ).Normalize180().AsDegrees(), 1e-8 );
}
} // namespace


BOOST_FIXTURE_TEST_SUITE( InteractiveRotation, ROTATION_FIXTURE )

BOOST_AUTO_TEST_CASE( SingleFootprintUsesInitialCursorRayAndFixedPivot )
{
    FOOTPRINT* fp = AddFootprint( pivot, -15.0 );
    PAD*       pad = new PAD( fp );
    pad->SetPosition( pivot + VECTOR2I( 5000000, 0 ) );
    fp->Add( pad );

    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 170.0 ) );
    rotation.Update( Ray( -166.3 ) );
    checkAngle( rotation.Delta(), 23.7 );

    BOARD_COMMIT commit( &manager, true, false );
    BOOST_REQUIRE( rotation.Apply( commit ) );
    BOOST_CHECK_EQUAL( fp->GetPosition(), pivot );
    checkAngle( fp->GetOrientation(), 8.7 );
    BOOST_CHECK_LE( ( VECTOR2D( pad->GetPosition() ) - Ray( 23.7 ) ).EuclideanNorm(), 2.0 );
    BOOST_CHECK_EQUAL( commit.GetStatus( fp ), CHT_MODIFY );
    commit.Revert();
    checkAngle( fp->GetOrientation(), -15.0 );
    BOOST_CHECK_EQUAL( fp->GetPosition(), pivot );
}


BOOST_AUTO_TEST_CASE( MixedSelectionRotatesRigidlyAndRevertsExactly )
{
    PCB_TRACK* track = new PCB_TRACK( &board );
    track->SetStart( pivot + VECTOR2I( 0, 5000000 ) );
    track->SetEnd( pivot + VECTOR2I( 5000000, 5000000 ) );
    board.Add( track );
    selection.Add( track );

    FOOTPRINT* a = AddFootprint( pivot + VECTOR2I( 5000000, 0 ), 10.0 );
    FOOTPRINT* b = AddFootprint( pivot - VECTOR2I( 5000000, 0 ), -35.0 );

    PCB_VIA* via = new PCB_VIA( &board );
    via->SetPosition( track->GetEnd() );
    board.Add( via );
    selection.Add( via );

    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 0 ) );
    rotation.Update( VECTOR2D( pivot ) + VECTOR2D( 4, -3 ) );

    BOARD_COMMIT commit( &manager, true, false );
    BOOST_REQUIRE( rotation.Apply( commit ) );
    BOOST_CHECK_EQUAL( a->GetPosition(), pivot + VECTOR2I( 4000000, -3000000 ) );
    BOOST_CHECK_EQUAL( b->GetPosition(), pivot + VECTOR2I( -4000000, 3000000 ) );
    BOOST_CHECK_EQUAL( track->GetStart(), pivot + VECTOR2I( 3000000, 4000000 ) );
    BOOST_CHECK_EQUAL( track->GetEnd(), pivot + VECTOR2I( 7000000, 1000000 ) );
    BOOST_CHECK_EQUAL( via->GetPosition(), track->GetEnd() );
    checkAngle( a->GetOrientation(), 46.869897645844 );
    checkAngle( b->GetOrientation(), 1.869897645844 );

    // A subsequent R snaps the first selected footprint and preserves the offset to the other.
    INTERACTIVE_ROTATION next( selection, pivot );
    next.Step( ANGLE_90 );
    BOOST_REQUIRE( next.Apply( commit ) );
    checkAngle( a->GetOrientation(), 90 );
    checkAngle( b->GetOrientation(), 45 );

    commit.Revert();
    BOOST_CHECK_EQUAL( a->GetPosition(), pivot + VECTOR2I( 5000000, 0 ) );
    BOOST_CHECK_EQUAL( b->GetPosition(), pivot - VECTOR2I( 5000000, 0 ) );
    BOOST_CHECK_EQUAL( track->GetStart(), pivot + VECTOR2I( 0, 5000000 ) );
    BOOST_CHECK_EQUAL( track->GetEnd(), pivot + VECTOR2I( 5000000, 5000000 ) );
    BOOST_CHECK_EQUAL( via->GetPosition(), track->GetEnd() );
    BOOST_CHECK_EQUAL( a->GetOrientation().AsDegrees(), 10.0 );
    BOOST_CHECK_EQUAL( b->GetOrientation().AsDegrees(), -35.0 );
}


BOOST_AUTO_TEST_CASE( ConfiguredStepSnapsInBothDirections )
{
    FOOTPRINT* fp = AddFootprint( pivot, 0 );

    for( double step : { 90.0, 45.0 } )
    {
        for( double sign : { 1.0, -1.0 } )
        {
            const EDA_ANGLE increment( sign * step, DEGREES_T );

            for( double start : { 23.7, -23.7, 0.0, step, -step, 180.0, -179.9, 179.9 } )
            {
                fp->SetOrientation( EDA_ANGLE( start, DEGREES_T ) );
                INTERACTIVE_ROTATION rotation( selection, pivot );
                const double target = sign * step * ( std::floor( sign * start / step ) + 1 );

                rotation.Step( increment );
                checkAngle( rotation.Orientation(), target );
                checkAngle( rotation.Delta(), target - start );
                rotation.Step( increment );
                checkAngle( rotation.Orientation(), target + sign * step );
                rotation.Step( -increment );
                checkAngle( rotation.Orientation(), target );
            }
        }
    }
}


BOOST_AUTO_TEST_CASE( LiveStepUsesAbsoluteOrientationAndCanResumePointerRotation )
{
    AddFootprint( pivot, 10.0 );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( pivot );
    rotation.Update( Ray( 23.7 ) );
    checkAngle( rotation.Orientation(), 23.7 );
    rotation.Step( ANGLE_45 );
    checkAngle( rotation.Orientation(), 45 );
    rotation.Step( ANGLE_45 );
    checkAngle( rotation.Orientation(), 90 );
    rotation.Step( -ANGLE_45 );
    checkAngle( rotation.Orientation(), 45 );
    rotation.Update( Ray( -20 ) );
    rotation.Update( pivot );
    checkAngle( rotation.Orientation(), -20 );
    rotation.Step( -ANGLE_90 );
    checkAngle( rotation.Orientation(), -90 );
}


BOOST_AUTO_TEST_CASE( CancelDoesNotRoundCoordinatesOrConvertRectangles )
{
    FOOTPRINT* fp = AddFootprint( pivot + VECTOR2I( 1234567, -7654321 ), 23.7 );
    PCB_SHAPE* rect = new PCB_SHAPE( &board, SHAPE_T::RECTANGLE );
    rect->SetStart( pivot );
    rect->SetEnd( pivot + VECTOR2I( 432109, 321098 ) );
    board.Add( rect );
    selection.Add( rect );

    {
        INTERACTIVE_ROTATION rotation( selection, pivot );
        rotation.Start( Ray( 30 ) );

        for( int i = 0; i < 1000; ++i )
            rotation.Update( Ray( i * 0.731 ) );

        rotation.Step( -ANGLE_45 );
    }

    BOOST_CHECK_EQUAL( fp->GetPosition(), pivot + VECTOR2I( 1234567, -7654321 ) );
    BOOST_CHECK_EQUAL( fp->GetOrientation().AsDegrees(), 23.7 );
    BOOST_CHECK( rect->GetShape() == SHAPE_T::RECTANGLE );
    BOOST_CHECK_EQUAL( rect->GetStart(), pivot );
    BOOST_CHECK_EQUAL( rect->GetEnd(), pivot + VECTOR2I( 432109, 321098 ) );
}


BOOST_AUTO_TEST_CASE( DirectedGeometryAndViaPairsProvideSnapReferences )
{
    PCB_TRACK track( &board );
    track.SetStart( pivot );
    track.SetEnd( pivot + VECTOR2I( 4000000, -3000000 ) );
    selection.Add( &track );
    INTERACTIVE_ROTATION line( selection, pivot );
    line.Step( ANGLE_45 );
    checkAngle( line.Delta(), 8.130102354156 );

    PCB_VIA a( &board );
    PCB_VIA b( &board );
    a.SetPosition( track.GetStart() );
    b.SetPosition( track.GetEnd() );
    selection.Clear();
    selection.Add( &a );
    selection.Add( &b );
    INTERACTIVE_ROTATION pair( selection, pivot );
    pair.Step( -ANGLE_90 );
    checkAngle( pair.Delta(), -36.869897645844 );
}


BOOST_AUTO_TEST_CASE( TextGraphicsAndZoneShareOneTransform )
{
    PCB_TEXT* text = new PCB_TEXT( &board );
    text->SetText( "Test" );
    text->SetPosition( pivot + VECTOR2I( 5000000, 0 ) );
    text->SetTextAngle( ANGLE_45 );
    board.Add( text );
    selection.Add( text );

    PCB_SHAPE* rect = new PCB_SHAPE( &board, SHAPE_T::RECTANGLE );
    rect->SetStart( pivot );
    rect->SetEnd( pivot + VECTOR2I( 5000000, 5000000 ) );
    board.Add( rect );
    selection.Add( rect );

    ZONE* zone = new ZONE( &board );
    zone->AppendCorner( pivot, -1 );
    zone->AppendCorner( text->GetPosition(), -1 );
    zone->AppendCorner( rect->GetEnd(), -1 );
    board.Add( zone );
    selection.Add( zone );

    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 0 ) );
    rotation.Update( VECTOR2D( pivot ) + VECTOR2D( 4, 3 ) );
    BOARD_COMMIT commit( &manager, true, false );
    BOOST_REQUIRE( rotation.Apply( commit ) );
    BOOST_CHECK_EQUAL( text->GetPosition(), pivot + VECTOR2I( 4000000, 3000000 ) );
    checkAngle( text->GetTextAngle(), 8.130102354156 );
    BOOST_CHECK_EQUAL( zone->GetCornerPosition( 1 ), text->GetPosition() );
    BOOST_CHECK_EQUAL( zone->GetCornerPosition( 2 ), pivot + VECTOR2I( 1000000, 7000000 ) );
    BOOST_CHECK( rect->GetShape() == SHAPE_T::POLY );

    commit.Revert();
    BOOST_CHECK( rect->GetShape() == SHAPE_T::RECTANGLE );
    BOOST_CHECK_EQUAL( zone->GetCornerPosition( 2 ), rect->GetEnd() );
    BOOST_CHECK_EQUAL( text->GetPosition(), pivot + VECTOR2I( 5000000, 0 ) );
    checkAngle( text->GetTextAngle(), 45 );
}


BOOST_AUTO_TEST_CASE( NoOpAndUnsafeRotationsNeverStagePartialEdits )
{
    FOOTPRINT* fp = AddFootprint( pivot, 0 );
    PCB_SHAPE* rect = new PCB_SHAPE( &board, SHAPE_T::RECTANGLE );
    rect->SetStart( pivot - VECTOR2I( 5000000, 5000000 ) );
    rect->SetEnd( pivot + VECTOR2I( 5000000, 5000000 ) );
    board.Add( rect );
    selection.Add( rect );

    BOARD_COMMIT commit( &manager, true, false );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    BOOST_CHECK( !rotation.Apply( commit ) );
    BOOST_CHECK( commit.Empty() );

    // At 45 degrees (-5, 5) relative to the pivot is above the test limit in Y
    // even though the other diagonal fits. Check before staging the footprint.
    rotation.Step( ANGLE_45 );
    const unsigned padding = std::numeric_limits<int>::max() - 18000000;
    BOOST_CHECK( !rotation.Apply( commit, padding ) );
    BOOST_CHECK( commit.Empty() );
    checkAngle( fp->GetOrientation(), 0 );
    BOOST_CHECK( rect->GetShape() == SHAPE_T::RECTANGLE );
}

using RESULT = INTERACTIVE_ROTATION::RESULT;


BOOST_AUTO_TEST_CASE( TypedOrientationPreviewsWithoutModifyingThenAppliesOnce )
{
    FOOTPRINT* fp = AddFootprint( pivot, 90 );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 20 ) );
    rotation.Update( Ray( 30 ) );
    BOOST_CHECK_EQUAL( rotation.Readout(), "100" );

    BOOST_CHECK( rotation.Key( '3' ) == RESULT::EDIT );
    checkAngle( rotation.Orientation(), 3 );
    rotation.Key( '7' );
    rotation.Key( '.' );
    BOOST_CHECK_EQUAL( rotation.Readout(), "37." );
    checkAngle( rotation.Orientation(), 37 );
    rotation.Key( '5' );
    rotation.Update( Ray( 30.01 ) );
    rotation.Update( Ray( 135 ) );
    BOOST_CHECK_EQUAL( rotation.Readout(), "37.5" );
    checkAngle( rotation.Orientation(), 37.5 );
    checkAngle( rotation.Delta(), -52.5 );
    checkAngle( fp->GetOrientation(), 90 );

    BOOST_REQUIRE( rotation.Key( WXK_RETURN ) == RESULT::ACCEPT );
    BOARD_COMMIT commit( &manager, true, false );
    BOOST_REQUIRE( rotation.Apply( commit ) );
    checkAngle( fp->GetOrientation(), 37.5 );
    commit.Revert();
    checkAngle( fp->GetOrientation(), 90 );
}


BOOST_AUTO_TEST_CASE( PartialNumbersCannotCommitAndEscapeDiscardsPreview )
{
    FOOTPRINT* fp = AddFootprint( pivot, -15 );
    BOARD_COMMIT commit( &manager, true, false );

    for( const std::string& partial : { "-", "+", ".", "-.", "+." } )
    {
        INTERACTIVE_ROTATION rotation( selection, pivot );
        rotation.Start( Ray( 0 ) );
        rotation.Update( Ray( 40 ) );

        for( char c : partial )
            rotation.Key( c );

        BOOST_CHECK( rotation.Typing() );
        BOOST_CHECK( !rotation.CanAccept() );
        BOOST_CHECK( rotation.Key( WXK_RETURN ) == RESULT::EDIT );
        BOOST_CHECK( !rotation.Apply( commit ) );
        checkAngle( rotation.Orientation(), 25 );

        rotation.Key( '5' );
        BOOST_CHECK( rotation.CanAccept() );
        const double magnitude = partial.back() == '.' ? 0.5 : 5.0;
        checkAngle( rotation.Orientation(), partial.front() == '-' ? -magnitude : magnitude );
        BOOST_CHECK( rotation.Key( WXK_ESCAPE ) == RESULT::CANCEL );
    }

    BOOST_CHECK( commit.Empty() );
    checkAngle( fp->GetOrientation(), -15 );
}


BOOST_AUTO_TEST_CASE( BackspaceDeleteAndReplacementRestorePointerTracking )
{
    AddFootprint( pivot, 0 );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 0 ) );
    rotation.Key( '-' );
    rotation.Key( '9' );
    rotation.Key( '.' );
    rotation.Key( '.' );
    rotation.Key( '+' );
    rotation.Key( '4' );
    BOOST_CHECK_EQUAL( rotation.Readout(), "-9.4" );
    rotation.Key( WXK_BACK );
    checkAngle( rotation.Orientation(), -9 );
    rotation.Key( WXK_BACK );
    rotation.Key( WXK_BACK );
    BOOST_CHECK_EQUAL( rotation.Readout(), "-" );
    BOOST_CHECK( !rotation.CanAccept() );
    rotation.Update( Ray( 11.25 ) );
    rotation.Key( WXK_BACK );
    BOOST_CHECK( !rotation.Typing() );
    checkAngle( rotation.Orientation(), 11.25 );
    rotation.Update( Ray( 30 ) );
    checkAngle( rotation.Orientation(), 30 );

    rotation.SelectAll();
    rotation.Key( '1' );
    rotation.Key( '2' );
    rotation.Key( '3' );
    rotation.Key( WXK_LEFT, true );
    rotation.Key( '4' );
    BOOST_CHECK_EQUAL( rotation.Readout(), "124" );
    rotation.Key( WXK_HOME );
    rotation.Key( WXK_DELETE );
    checkAngle( rotation.Orientation(), 24 );
    rotation.Key( WXK_CONTROL_A );
    rotation.Key( '+' );
    rotation.Key( '6' );
    BOOST_CHECK_EQUAL( rotation.Readout(), "+6" );
    rotation.Key( WXK_DELETE );
    BOOST_CHECK( !rotation.Typing() );
    BOOST_CHECK( rotation.Key( WXK_DELETE ) == RESULT::EDIT );
    checkAngle( rotation.Orientation(), 30 );
    BOOST_CHECK( rotation.Key( WXK_RETURN ) == RESULT::ACCEPT );
}


BOOST_AUTO_TEST_CASE( NumpadEntryRotatesMultipleItemsAboutOnePivot )
{
    FOOTPRINT* a = AddFootprint( pivot + VECTOR2I( 5000000, 0 ), 30 );
    FOOTPRINT* b = AddFootprint( pivot - VECTOR2I( 5000000, 0 ), -15 );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( pivot );
    rotation.Key( WXK_NUMPAD_SUBTRACT );
    rotation.Key( WXK_NUMPAD1 );
    rotation.Key( WXK_NUMPAD5 );
    rotation.Key( WXK_NUMPAD_DECIMAL );
    rotation.Key( WXK_NUMPAD5 );
    BOOST_CHECK_EQUAL( rotation.Readout(), "-15.5" );
    checkAngle( rotation.Delta(), -45.5 );
    BOOST_REQUIRE( rotation.Key( WXK_NUMPAD_ENTER ) == RESULT::ACCEPT );

    BOARD_COMMIT commit( &manager, true, false );
    BOOST_REQUIRE( rotation.Apply( commit ) );
    checkAngle( a->GetOrientation(), -15.5 );
    checkAngle( b->GetOrientation(), -60.5 );
    BOOST_CHECK_LE( ( VECTOR2D( a->GetPosition() ) - Ray( -45.5 ) ).EuclideanNorm(), 2 );
    BOOST_CHECK_LE( ( VECTOR2D( b->GetPosition() ) - Ray( 134.5 ) ).EuclideanNorm(), 2 );
    commit.Revert();
    checkAngle( a->GetOrientation(), 30 );
    checkAngle( b->GetOrientation(), -15 );
}


BOOST_AUTO_TEST_CASE( RotationHotkeysSnapFromTypedOrientationAndExitEntry )
{
    AddFootprint( pivot, -20 );
    INTERACTIVE_ROTATION rotation( selection, pivot );
    rotation.Start( Ray( 0 ) );
    rotation.Key( '3' );
    rotation.Key( '7' );
    BOOST_CHECK( rotation.Key( 'R' ) == RESULT::PASS );
    rotation.Step( ANGLE_45 );
    BOOST_CHECK( !rotation.Typing() );
    BOOST_CHECK_EQUAL( rotation.Readout(), "45" );
    rotation.Key( '-' );
    rotation.Key( '1' );
    BOOST_CHECK( rotation.Key( 'R', true ) == RESULT::PASS );
    rotation.Step( -ANGLE_45 );
    checkAngle( rotation.Orientation(), -45 );
    rotation.Key( '.' );
    rotation.Step( ANGLE_45 );
    BOOST_CHECK_EQUAL( rotation.Readout(), "0" );
    BOOST_CHECK( rotation.Key( WXK_RETURN ) == RESULT::ACCEPT );
    rotation.Update( Ray( 30 ) );
    checkAngle( rotation.Orientation(), 10 );
}

BOOST_AUTO_TEST_SUITE_END()
