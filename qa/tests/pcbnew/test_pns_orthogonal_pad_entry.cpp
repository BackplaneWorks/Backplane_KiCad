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

/**
 * "Orthogonal pad entry/exit" in the interactive router: tracks leave and enter pads straight
 * along the pad's own axes, a track width past the pad edge, before they bend.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <board.h>
#include <board_design_settings.h>
#include <footprint.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_track.h>
#include <settings/settings_manager.h>

#include <geometry/shape_circle.h>
#include <geometry/shape_rect.h>
#include <geometry/shape_simple.h>

#include <router/pns_itemset.h>
#include <router/pns_kicad_iface.h>
#include <router/pns_line.h>
#include <router/pns_node.h>
#include <router/pns_pad_entry.h>
#include <router/pns_placement_algo.h>
#include <router/pns_router.h>
#include <router/pns_routing_settings.h>
#include <router/pns_sizes_settings.h>
#include <router/pns_solid.h>

#include <cmath>
#include <memory>


namespace
{

const int TRACK_W = 250000;


// A rectangular SMD pad as the KiCad interface builds it: axis-aligned rects stay SH_RECT, any
// other rotation becomes a polygon
std::unique_ptr<PNS::SOLID> makeRectPad( const VECTOR2I& aPos, const VECTOR2I& aSize,
                                         const EDA_ANGLE& aAngle, PNS::NET_HANDLE aNet )
{
    auto pad = std::make_unique<PNS::SOLID>();

    // Before the shape: SetPos() moves a shape that is already there
    pad->SetPos( aPos );

    double deg = aAngle.Normalized().AsDegrees();

    if( std::fmod( deg, 90.0 ) == 0.0 )
    {
        VECTOR2I size = ( std::fmod( deg, 180.0 ) == 0.0 ) ? aSize : VECTOR2I( aSize.y, aSize.x );
        pad->SetShape( new SHAPE_RECT( aPos - size / 2, size.x, size.y ) );
    }
    else
    {
        SHAPE_SIMPLE* poly = new SHAPE_SIMPLE;

        for( VECTOR2I c : { VECTOR2I( -aSize.x / 2, -aSize.y / 2 ), VECTOR2I( aSize.x / 2, -aSize.y / 2 ),
                            VECTOR2I( aSize.x / 2, aSize.y / 2 ), VECTOR2I( -aSize.x / 2, aSize.y / 2 ) } )
        {
            RotatePoint( c, aAngle );
            poly->Append( aPos + c );
        }

        pad->SetShape( poly );
    }

    pad->SetOrientation( aAngle );
    pad->SetLayers( PNS_LAYER_RANGE( F_Cu ) );
    pad->SetNet( aNet );
    pad->SetRoutable( true );

    return pad;
}


PNS::LINE makeLine( const SHAPE_LINE_CHAIN& aChain, PNS::NET_HANDLE aNet )
{
    PNS::LINE line;
    line.SetShape( aChain );
    line.SetWidth( TRACK_W );
    line.SetLayer( F_Cu );
    line.SetNet( aNet );
    return line;
}


// The first segment of aLine is along aAxis (a unit vector)
bool leavesAlong( const SHAPE_LINE_CHAIN& aLine, const VECTOR2D& aAxis )
{
    if( aLine.SegmentCount() < 1 )
        return false;

    VECTOR2D d( aLine.CSegment( 0 ).B - aLine.CSegment( 0 ).A );
    d = d / d.EuclideanNorm();

    return d.x * aAxis.x + d.y * aAxis.y > 0.9999;
}


bool isAxisOf( const VECTOR2D& aDir, const PNS::ITEM* aPad )
{
    for( const VECTOR2D& axis : PNS::PAD_ENTRY::PadAxes( aPad ) )
    {
        if( aDir.x * axis.x + aDir.y * axis.y > 0.9999 )
            return true;
    }

    return false;
}

} // anonymous namespace


BOOST_AUTO_TEST_SUITE( PNSOrthogonalPadEntry )


BOOST_AUTO_TEST_CASE( SettingIsOffByDefaultAndToggles )
{
    PNS::ROUTING_SETTINGS settings( nullptr, "" );

    BOOST_CHECK( !settings.GetOrthogonalPadEntry() );

    settings.SetOrthogonalPadEntry( true );
    BOOST_CHECK( settings.GetOrthogonalPadEntry() );

    settings.SetOrthogonalPadEntry( false );
    BOOST_CHECK( !settings.GetOrthogonalPadEntry() );
}


BOOST_AUTO_TEST_CASE( PadAxesFollowTheRotation )
{
    PNS::NET_HANDLE net = (PNS::NET_HANDLE) 1;

    for( double deg : { 0.0, 90.0, 180.0, 270.0, 30.0, 45.0, -20.0 } )
    {
        BOOST_TEST_CONTEXT( "rotation " << deg )
        {
            auto pad = makeRectPad( VECTOR2I( 0, 0 ), VECTOR2I( 1600000, 800000 ),
                                    EDA_ANGLE( deg, DEGREES_T ), net );

            std::array<VECTOR2D, 4> axes = PNS::PAD_ENTRY::PadAxes( pad.get() );

            // Four unit vectors at right angles to each other
            for( int i = 0; i < 4; i++ )
            {
                BOOST_CHECK_CLOSE( axes[i].EuclideanNorm(), 1.0, 1e-6 );

                const VECTOR2D& a = axes[i];
                const VECTOR2D& b = axes[( i + 1 ) % 4];
                BOOST_CHECK_SMALL( a.x * b.x + a.y * b.y, 1e-9 );
            }

            // The pad's long side lies along one of them: the edge distance along the axis is
            // half the length there and half the width across
            int alongLong = PNS::PAD_ENTRY::DistanceToPadEdge( pad.get(), F_Cu, VECTOR2I( 0, 0 ), axes[0] );
            int alongShort = PNS::PAD_ENTRY::DistanceToPadEdge( pad.get(), F_Cu, VECTOR2I( 0, 0 ), axes[1] );

            BOOST_CHECK_LE( std::abs( alongLong - 800000 ), 3 );
            BOOST_CHECK_LE( std::abs( alongShort - 400000 ), 3 );
        }
    }

    // A round pad follows its orientation too
    PNS::SOLID circle;
    circle.SetShape( new SHAPE_CIRCLE( VECTOR2I( 0, 0 ), 500000 ) );
    circle.SetOrientation( ANGLE_45 );
    circle.SetLayers( PNS_LAYER_RANGE( F_Cu ) );

    VECTOR2D diag = PNS::PAD_ENTRY::PadAxes( &circle )[0];
    BOOST_CHECK_CLOSE( std::abs( diag.x ), M_SQRT1_2, 1e-6 );
    BOOST_CHECK_CLOSE( std::abs( diag.y ), M_SQRT1_2, 1e-6 );
}


// A diagonal exit from the pad centre (what the router does by default for a target at 45
// degrees) is rebuilt as a stub along the pad's axis that clears the pad edge before the bend
BOOST_AUTO_TEST_CASE( DiagonalExitIsRebuilt )
{
    PNS::NET_HANDLE net = (PNS::NET_HANDLE) 1;

    for( double deg : { 0.0, 90.0, 30.0, 45.0, 135.0, -60.0 } )
    {
        BOOST_TEST_CONTEXT( "rotation " << deg )
        {
            const VECTOR2I c( 10000000, 10000000 );
            auto pad = makeRectPad( c, VECTOR2I( 1600000, 800000 ), EDA_ANGLE( deg, DEGREES_T ), net );

            // Straight out at an angle that is not one of the pad's axes
            VECTOR2I target = c + VECTOR2I( 4000000, -2600000 );
            SHAPE_LINE_CHAIN chain( { c, target } );
            PNS::LINE line = makeLine( chain, net );

            BOOST_CHECK( !PNS::PAD_ENTRY::IsCleanExit( chain, pad.get(), F_Cu, TRACK_W ) );

            SHAPE_LINE_CHAIN fixed( chain );
            PNS::PAD_ENTRY::RESULT r = PNS::PAD_ENTRY::FixExit( fixed, pad.get(), line, nullptr, false,
                                                                DIRECTION_45::MITERED_45 );

            BOOST_REQUIRE( r == PNS::PAD_ENTRY::RESULT::FIXED );
            BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( fixed, pad.get(), F_Cu, TRACK_W ) );

            // Same ends
            BOOST_CHECK( fixed.CPoint( 0 ) == c );
            BOOST_CHECK( fixed.CLastPoint() == target );

            // The first segment is along a pad axis and reaches a track width past the edge
            VECTOR2D d( fixed.CSegment( 0 ).B - fixed.CSegment( 0 ).A );
            double   len = d.EuclideanNorm();
            d = d / len;

            BOOST_CHECK( isAxisOf( d, pad.get() ) );

            int edge = PNS::PAD_ENTRY::DistanceToPadEdge( pad.get(), F_Cu, c, d );
            BOOST_CHECK_GE( len + 2, edge + TRACK_W );

            // The first bend sits outside the pad
            BOOST_CHECK( !pad->Shape( F_Cu )->Collide( fixed.CPoint( 1 ), 0 ) );

            // and the clean line is not changed again
            SHAPE_LINE_CHAIN again( fixed );
            BOOST_CHECK( PNS::PAD_ENTRY::FixExit( again, pad.get(), line, nullptr, false,
                                                  DIRECTION_45::MITERED_45 )
                         == PNS::PAD_ENTRY::RESULT::ALREADY_CLEAN );
            BOOST_CHECK( again.CPoints() == fixed.CPoints() );
        }
    }
}


// Exits in the 45-degree corner modes bend by 45 degrees (no right angle after the stub); in
// the 90-degree modes they bend square
BOOST_AUTO_TEST_CASE( BendAfterTheStubFollowsTheCornerMode )
{
    PNS::NET_HANDLE net = (PNS::NET_HANDLE) 1;
    const VECTOR2I  c( 0, 0 );
    auto            pad = makeRectPad( c, VECTOR2I( 1600000, 800000 ), ANGLE_0, net );

    VECTOR2I         target( 5000000, -3000000 );
    SHAPE_LINE_CHAIN chain( { c, target } );
    PNS::LINE        line = makeLine( chain, net );

    SHAPE_LINE_CHAIN fixed45( chain );
    BOOST_REQUIRE( PNS::PAD_ENTRY::FixExit( fixed45, pad.get(), line, nullptr, false,
                                            DIRECTION_45::MITERED_45 )
                   == PNS::PAD_ENTRY::RESULT::FIXED );

    for( int i = 0; i + 1 < fixed45.SegmentCount(); i++ )
    {
        DIRECTION_45 a( fixed45.CSegment( i ) );
        DIRECTION_45 b( fixed45.CSegment( i + 1 ) );
        BOOST_CHECK( a.Angle( b ) == DIRECTION_45::ANG_OBTUSE );
    }

    // Leaves along +x, the pad's long axis pointing at the target
    BOOST_CHECK( leavesAlong( fixed45, VECTOR2D( 1, 0 ) ) );

    SHAPE_LINE_CHAIN fixed90( chain );
    BOOST_REQUIRE( PNS::PAD_ENTRY::FixExit( fixed90, pad.get(), line, nullptr, false,
                                            DIRECTION_45::MITERED_90 )
                   == PNS::PAD_ENTRY::RESULT::FIXED );

    for( int i = 0; i < fixed90.SegmentCount(); i++ )
    {
        SEG s = fixed90.CSegment( i );
        BOOST_CHECK( s.A.x == s.B.x || s.A.y == s.B.y );
    }
}


// An entry into a pad at the far end is rebuilt the same way, and a clean exit at the start is
// kept while doing it
BOOST_AUTO_TEST_CASE( EntryAndExitTogether )
{
    PNS::NET_HANDLE net = (PNS::NET_HANDLE) 1;

    auto startPad = makeRectPad( VECTOR2I( 0, 0 ), VECTOR2I( 1600000, 800000 ), ANGLE_0, net );
    auto endPad = makeRectPad( VECTOR2I( 6000000, -4500000 ), VECTOR2I( 1600000, 800000 ),
                               EDA_ANGLE( 30.0, DEGREES_T ), net );

    PNS::LINE line = makeLine( SHAPE_LINE_CHAIN( { VECTOR2I( 0, 0 ), VECTOR2I( 6000000, -4500000 ) } ), net );

    BOOST_REQUIRE( PNS::PAD_ENTRY::Enforce( line, startPad.get(), endPad.get(), nullptr, false,
                                            DIRECTION_45::MITERED_45 ) );

    BOOST_CHECK( line.CLine().CPoint( 0 ) == VECTOR2I( 0, 0 ) );
    BOOST_CHECK( line.CLine().CLastPoint() == VECTOR2I( 6000000, -4500000 ) );
    BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( line.CLine(), startPad.get(), F_Cu, TRACK_W ) );
    BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( line.CLine().Reverse(), endPad.get(), F_Cu, TRACK_W ) );
}


// The interactive router itself, on a board: a single-pad footprint at several rotations
struct ORTHO_ROUTER_FIXTURE
{
    ORTHO_ROUTER_FIXTURE()
    {
        m_board = std::make_unique<BOARD>();
        m_net = new NETINFO_ITEM( m_board.get(), wxT( "SIG" ), 1 );
        m_board->Add( m_net );
        m_other = new NETINFO_ITEM( m_board.get(), wxT( "OTHER" ), 2 );
        m_board->Add( m_other );
    }

    PAD* addPad( const VECTOR2I& aPos, const EDA_ANGLE& aAngle, NETINFO_ITEM* aNet,
                 const VECTOR2I& aSize = VECTOR2I( 1600000, 800000 ) )
    {
        FOOTPRINT* fp = new FOOTPRINT( m_board.get() );
        PAD*       pad = new PAD( fp );

        pad->SetAttribute( PAD_ATTRIB::SMD );
        pad->SetShape( PADSTACK::ALL_LAYERS, PAD_SHAPE::RECTANGLE );
        pad->SetSize( PADSTACK::ALL_LAYERS, aSize );
        pad->SetLayerSet( PAD::SMDMask() );
        pad->SetNumber( wxT( "1" ) );
        pad->SetPosition( VECTOR2I( 0, 0 ) );
        pad->SetNet( aNet );
        fp->Add( pad );

        fp->SetPosition( aPos );
        fp->SetOrientation( aAngle );
        m_board->Add( fp );

        return pad;
    }

    void startRouter( PNS::PNS_MODE aMode, bool aOrtho )
    {
        // One router at a time: a router's destructor clears ROUTER::GetInstance()
        stop();
        m_router.reset();
        m_iface.reset();

        m_iface = std::make_unique<PNS_KICAD_IFACE_BASE>();
        m_router = std::make_unique<PNS::ROUTER>();
        m_settings = std::make_unique<PNS::ROUTING_SETTINGS>( nullptr, "" );

        m_settings->SetMode( aMode );
        m_settings->SetOrthogonalPadEntry( aOrtho );

        m_iface->SetBoard( m_board.get() );
        m_router->SetInterface( m_iface.get() );
        m_router->ClearWorld();
        m_router->SyncWorld();
        m_router->LoadSettings( m_settings.get() );
        m_router->SetMode( PNS::PNS_MODE_ROUTE_SINGLE );
    }

    // Start on aPad, move to aTarget (over aEndPad when given), and return the placer's line
    std::optional<PNS::LINE> route( PAD* aPad, const VECTOR2I& aTarget, PAD* aEndPad = nullptr )
    {
        PNS::ITEM* startItem = m_router->GetWorld()->FindItemByParent( aPad );

        if( !startItem )
            return std::nullopt;

        PNS::SIZES_SETTINGS sizes( m_router->Sizes() );
        m_iface->SetStartLayerFromPCBNew( F_Cu );
        m_iface->ImportSizes( sizes, startItem, nullptr, aPad->GetPosition() );
        sizes.SetTrackWidth( TRACK_W );
        m_router->UpdateSizes( sizes );

        if( !m_router->StartRouting( aPad->GetPosition(), startItem, m_iface->GetPNSLayerFromBoardLayer( F_Cu ) ) )
            return std::nullopt;

        PNS::ITEM* endItem = aEndPad ? m_router->GetWorld()->FindItemByParent( aEndPad ) : nullptr;

        // Approach the target in a few steps, as the mouse would
        const VECTOR2I start = aPad->GetPosition();

        for( int step = 1; step <= 4; step++ )
            m_router->Move( start + ( aTarget - start ) * step / 4, step == 4 ? endItem : nullptr );

        std::optional<PNS::LINE> result;

        const PNS::ITEM_SET traces = m_router->Placer()->Traces();

        for( const PNS::ITEM* item : traces.CItems() )
        {
            if( item->Kind() == PNS::ITEM::LINE_T )
                result = *static_cast<const PNS::LINE*>( item );
        }

        return result;
    }

    void stop()
    {
        if( m_router && m_router->RoutingInProgress() )
            m_router->StopRouting();
    }

    ~ORTHO_ROUTER_FIXTURE()
    {
        stop();
        m_router.reset();
        m_iface.reset();
    }

    SETTINGS_MANAGER                       m_settingsManager;
    std::unique_ptr<BOARD>                 m_board;
    NETINFO_ITEM*                          m_net = nullptr;
    NETINFO_ITEM*                          m_other = nullptr;
    std::unique_ptr<PNS_KICAD_IFACE_BASE>  m_iface;
    std::unique_ptr<PNS::ROUTER>           m_router;
    std::unique_ptr<PNS::ROUTING_SETTINGS> m_settings;
};


BOOST_FIXTURE_TEST_CASE( RouterLeavesPadsOrthogonally, ORTHO_ROUTER_FIXTURE )
{
    const VECTOR2I padPos( 50000000, 50000000 );

    for( double deg : { 0.0, 90.0, 30.0, 45.0, 200.0 } )
    {
        PAD* pad = addPad( padPos + VECTOR2I( KiROUND( deg ) * 200000, 0 ), EDA_ANGLE( deg, DEGREES_T ), m_net );

        for( PNS::PNS_MODE mode : { PNS::RM_Walkaround, PNS::RM_Shove, PNS::RM_MarkObstacles } )
        {
            BOOST_TEST_CONTEXT( "rotation " << deg << " mode " << (int) mode )
            {
                startRouter( mode, true );

                // Out at an angle that is none of the pad's axes
                std::optional<PNS::LINE> line = route( pad, pad->GetPosition() + VECTOR2I( 5000000, -3300000 ) );

                BOOST_REQUIRE( line.has_value() );
                BOOST_REQUIRE( line->SegmentCount() >= 1 );

                const PNS::ITEM* solid = m_router->GetWorld()->FindItemByParent( pad );
                BOOST_REQUIRE( solid );

                BOOST_CHECK( line->CLine().CPoint( 0 ) == pad->GetPosition() );
                BOOST_CHECK_MESSAGE( PNS::PAD_ENTRY::IsCleanExit( line->CLine(), solid, line->Layer(), line->Width() ),
                                     "exit not orthogonal: " << line->CLine().Format() );

                // and committing it is allowed (it does not collide)
                BOOST_CHECK( !m_router->GetWorld()->CheckColliding( &*line ) );

                stop();
            }
        }
    }
}


// The same route with the setting off is KiCad's own: a straight diagonal out of the pad centre
BOOST_FIXTURE_TEST_CASE( RouterUnchangedWhenOff, ORTHO_ROUTER_FIXTURE )
{
    PAD* pad = addPad( VECTOR2I( 50000000, 50000000 ), ANGLE_0, m_net );
    const VECTOR2I target = pad->GetPosition() + VECTOR2I( 4000000, -4000000 );

    startRouter( PNS::RM_Walkaround, false );
    std::optional<PNS::LINE> off = route( pad, target );
    BOOST_REQUIRE( off.has_value() );
    stop();

    startRouter( PNS::RM_Walkaround, true );
    std::optional<PNS::LINE> on = route( pad, target );
    BOOST_REQUIRE( on.has_value() );
    stop();

    const PNS::ITEM* solid = m_router->GetWorld()->FindItemByParent( pad );

    BOOST_TEST_MESSAGE( "off: " << off->CLine().Format() );
    BOOST_TEST_MESSAGE( "on:  " << on->CLine().Format() );

    // Off: one diagonal segment from the centre, leaving through the pad corner
    BOOST_CHECK_EQUAL( off->SegmentCount(), 1 );
    BOOST_CHECK( !PNS::PAD_ENTRY::IsCleanExit( off->CLine(), solid, F_Cu, TRACK_W ) );

    // On: a stub along +x (or -y) first
    BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( on->CLine(), solid, F_Cu, TRACK_W ) );
    BOOST_CHECK( on->CLine().CLastPoint() == target );
}


// Ending on a pad: the entry is orthogonal to the end pad as well
BOOST_FIXTURE_TEST_CASE( RouterEntersPadsOrthogonally, ORTHO_ROUTER_FIXTURE )
{
    PAD* from = addPad( VECTOR2I( 50000000, 50000000 ), ANGLE_0, m_net );
    PAD* to = addPad( VECTOR2I( 56000000, 45500000 ), EDA_ANGLE( 30.0, DEGREES_T ), m_net );

    for( PNS::PNS_MODE mode : { PNS::RM_Walkaround, PNS::RM_Shove, PNS::RM_MarkObstacles } )
    {
        BOOST_TEST_CONTEXT( "mode " << (int) mode )
        {
            startRouter( mode, true );

            std::optional<PNS::LINE> line = route( from, to->GetPosition(), to );
            BOOST_REQUIRE( line.has_value() );

            const PNS::ITEM* fromSolid = m_router->GetWorld()->FindItemByParent( from );
            const PNS::ITEM* toSolid = m_router->GetWorld()->FindItemByParent( to );

            BOOST_TEST_MESSAGE( line->CLine().Format() );

            BOOST_CHECK( line->CLine().CLastPoint() == to->GetPosition() );
            BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( line->CLine(), fromSolid, F_Cu, TRACK_W ) );
            BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( line->CLine().Reverse(), toSolid, F_Cu, TRACK_W ) );

            stop();
        }
    }
}


// With a node to check against, an exit that would run into another net's copper is not taken:
// another axis is, or the line is left alone when none fits
BOOST_FIXTURE_TEST_CASE( CollidingExitsAreAvoided, ORTHO_ROUTER_FIXTURE )
{
    const VECTOR2I c( 50000000, 50000000 );
    PAD*           pad = addPad( c, ANGLE_0, m_net );

    // A wall of another net just right of the pad blocks the +x exit
    addPad( c + VECTOR2I( 1300000, 0 ), ANGLE_0, m_other, VECTOR2I( 300000, 3000000 ) );

    startRouter( PNS::RM_Walkaround, true );

    PNS::NODE*       world = m_router->GetWorld();
    const PNS::ITEM* solid = world->FindItemByParent( pad );
    BOOST_REQUIRE( solid );

    const VECTOR2I target = c + VECTOR2I( 4000000, -4000000 );
    PNS::LINE      line = makeLine( SHAPE_LINE_CHAIN( { c, target } ), solid->Net() );

    SHAPE_LINE_CHAIN freeExit( line.CLine() );
    BOOST_REQUIRE( PNS::PAD_ENTRY::FixExit( freeExit, solid, line, world, false, DIRECTION_45::MITERED_45 )
                   == PNS::PAD_ENTRY::RESULT::FIXED );

    // Not through the wall: up, along -y
    BOOST_CHECK_MESSAGE( leavesAlong( freeExit, VECTOR2D( 0, -1 ) ), freeExit.Format() );

    PNS::LINE probe = makeLine( freeExit, solid->Net() );
    BOOST_CHECK( !world->CheckColliding( &probe ) );

    // The exit straight out along +x, a track width past the pad edge, is the one the wall blocks
    PNS::LINE straightOut = makeLine( SHAPE_LINE_CHAIN( { c, c + VECTOR2I( 800000 + TRACK_W, 0 ) } ), solid->Net() );
    BOOST_CHECK( world->CheckColliding( &straightOut ) );

    // The router in walkaround mode takes the free exit too
    std::optional<PNS::LINE> routed = route( pad, target );
    BOOST_REQUIRE( routed.has_value() );
    BOOST_TEST_MESSAGE( routed->CLine().Format() );
    BOOST_CHECK( PNS::PAD_ENTRY::IsCleanExit( routed->CLine(), solid, F_Cu, TRACK_W ) );
    BOOST_CHECK( !world->CheckColliding( &*routed ) );
    stop();

    // Boxed in on every side: nothing clean fits, and the line is left as it was
    addPad( c + VECTOR2I( -1300000, 0 ), ANGLE_0, m_other, VECTOR2I( 300000, 3000000 ) );
    addPad( c + VECTOR2I( 0, 900000 ), ANGLE_0, m_other, VECTOR2I( 3000000, 300000 ) );
    addPad( c + VECTOR2I( 0, -900000 ), ANGLE_0, m_other, VECTOR2I( 3000000, 300000 ) );

    startRouter( PNS::RM_Walkaround, true );
    world = m_router->GetWorld();
    solid = world->FindItemByParent( pad );
    BOOST_REQUIRE( solid );

    SHAPE_LINE_CHAIN boxed( line.CLine() );
    BOOST_CHECK( PNS::PAD_ENTRY::FixExit( boxed, solid, line, world, false, DIRECTION_45::MITERED_45 )
                 == PNS::PAD_ENTRY::RESULT::NOT_POSSIBLE );
    BOOST_CHECK( boxed.CPoints() == line.CLine().CPoints() );
}


BOOST_AUTO_TEST_SUITE_END()
