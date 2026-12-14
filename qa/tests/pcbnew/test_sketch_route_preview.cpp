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


/*
 * What the Sketch Route tool does with the router between a guide and its acceptance: routes
 * are made on a branch of the world, shown, and then either kept or thrown away for another go.
 * Throwing them away has to leave the world as it was.
 */

#include <qa_utils/wx_utils/unit_test_utils.h>

#include <board.h>
#include <board_design_settings.h>
#include <netclass.h>
#include <project/net_settings.h>
#include <footprint.h>
#include <pad.h>
#include <pcb_shape.h>
#include <pcb_track.h>
#include <connectivity/connectivity_data.h>
#include <drc/drc_engine.h>
#include <router/pns_kicad_iface.h>
#include <router/pns_node.h>
#include <router/pns_router.h>
#include <router/pns_routing_settings.h>
#include <router/pns_segment.h>
#include <router/pns_sketch_router.h>

#include <algorithm>
#include <memory>
#include <set>
#include <tuple>


namespace
{

VECTOR2I mm( double aX, double aY )
{
    return VECTOR2I( pcbIUScale.mmToIU( aX ), pcbIUScale.mmToIU( aY ) );
}


/// A 40 x 30 mm two layer board with a four bit bus between two footprints, and a router on it
struct PREVIEW_BOARD
{
    PREVIEW_BOARD()
    {
        m_board = std::make_unique<BOARD>();
        m_board->SetCopperLayerCount( 2 );
        m_board->SetEnabledLayers( m_board->GetEnabledLayers() | LSET::AllCuMask( 2 )
                                   | LSET( { Edge_Cuts } ) );

        BOARD_DESIGN_SETTINGS& bds = m_board->GetDesignSettings();
        bds.m_NetSettings->GetDefaultNetclass()->SetClearance( pcbIUScale.mmToIU( 0.2 ) );
        bds.m_NetSettings->GetDefaultNetclass()->SetTrackWidth( pcbIUScale.mmToIU( 0.25 ) );
        bds.m_NetSettings->GetDefaultNetclass()->SetViaDiameter( pcbIUScale.mmToIU( 0.6 ) );
        bds.m_NetSettings->GetDefaultNetclass()->SetViaDrill( pcbIUScale.mmToIU( 0.3 ) );
        bds.m_MinClearance = pcbIUScale.mmToIU( 0.2 );

        PCB_SHAPE* outline = new PCB_SHAPE( m_board.get(), SHAPE_T::RECTANGLE );
        outline->SetLayer( Edge_Cuts );
        outline->SetStart( VECTOR2I( 0, 0 ) );
        outline->SetEnd( mm( 40, 30 ) );
        outline->SetWidth( pcbIUScale.mmToIU( 0.1 ) );
        m_board->Add( outline );

        FOOTPRINT* left = addFootprint( mm( 5, 7.25 ) );
        FOOTPRINT* right = addFootprint( mm( 35, 7.25 ) );

        for( int i = 0; i < 4; i++ )
        {
            NETINFO_ITEM* net = new NETINFO_ITEM( m_board.get(), wxString::Format( wxT( "B%d" ), i ),
                                                  m_board->GetNetCount() );
            m_board->Add( net );

            m_pads.push_back( addPad( left, mm( 5, 5 + 1.5 * i ), net ) );
            m_pads.push_back( addPad( right, mm( 35, 5 + 1.5 * i ), net ) );
        }
    }

    /// Call once the board has everything the test wants on it
    void Start()
    {
        // The router reads its clearances through the DRC engine
        auto engine = std::make_shared<DRC_ENGINE>( m_board.get(), &m_board->GetDesignSettings() );
        engine->InitEngine( wxFileName() );
        m_board->GetDesignSettings().m_DRCEngine = engine;

        m_board->BuildListOfNets();
        m_board->BuildConnectivity();

        m_settings = std::make_unique<PNS::ROUTING_SETTINGS>( nullptr, "" );
        m_iface.SetBoard( m_board.get() );
        m_router.SetInterface( &m_iface );
        m_router.ClearWorld();
        m_router.SyncWorld();
        m_router.LoadSettings( m_settings.get() );

        m_connections = PNS::SKETCH_ROUTER::CollectConnections( m_board.get(), m_router.GetWorld(),
                                                                m_pads );
    }

    FOOTPRINT* addFootprint( const VECTOR2I& aPos )
    {
        FOOTPRINT* fp = new FOOTPRINT( m_board.get() );
        fp->SetReference( wxString::Format( wxT( "U%d" ), (int) m_board->Footprints().size() + 1 ) );
        fp->SetPosition( aPos );
        m_board->Add( fp );
        return fp;
    }

    PAD* addPad( FOOTPRINT* aFootprint, const VECTOR2I& aPos, NETINFO_ITEM* aNet )
    {
        PAD* pad = new PAD( aFootprint );
        pad->SetNumber( wxString::Format( wxT( "%d" ), (int) aFootprint->Pads().size() + 1 ) );
        pad->SetAttribute( PAD_ATTRIB::SMD );
        pad->SetLayerSet( PAD::SMDMask() );
        pad->SetShape( PADSTACK::ALL_LAYERS, PAD_SHAPE::RECTANGLE );
        pad->SetSize( PADSTACK::ALL_LAYERS, mm( 1.0, 0.6 ) );
        pad->SetPosition( aPos );
        pad->SetNet( aNet );
        aFootprint->Add( pad );
        return pad;
    }

    /// One go of the router, as the tool makes it: a router of its own, the result on a branch
    struct ATTEMPT
    {
        std::unique_ptr<PNS::SKETCH_ROUTER> m_router;
        std::unique_ptr<PNS::NODE>          m_branch;
        PNS::SKETCH_ROUTER_STATS            m_stats;

        /// Every segment of the branch as (net, layer, ends), sorted: the routes' geometry
        std::vector<std::tuple<PNS::NET_HANDLE, int, int, int, int, int>> Segments() const
        {
            std::vector<std::tuple<PNS::NET_HANDLE, int, int, int, int, int>> segments;

            if( !m_branch )
                return segments;

            PNS::NODE::ITEM_VECTOR removed, added;
            m_branch->GetUpdatedItems( removed, added );

            BOOST_CHECK( removed.empty() );

            for( PNS::ITEM* item : added )
            {
                if( item->Kind() != PNS::ITEM::SEGMENT_T )
                    continue;

                const SEG& seg = static_cast<PNS::SEGMENT*>( item )->Seg();

                segments.emplace_back( item->Net(), item->Layer(), seg.A.x, seg.A.y, seg.B.x, seg.B.y );
            }

            std::sort( segments.begin(), segments.end() );
            return segments;
        }

        /// As the tool's ATTEMPT::Discard(): the branch goes first, then the router that made it
        void Discard()
        {
            m_branch.reset();
            m_router.reset();
        }
    };

    ATTEMPT Route( const SHAPE_LINE_CHAIN& aGuide, PCB_LAYER_ID aLayer = F_Cu )
    {
        ATTEMPT attempt;

        attempt.m_router = std::make_unique<PNS::SKETCH_ROUTER>( &m_router );

        PNS::SKETCH_ROUTER_OPTIONS& options = attempt.m_router->Options();

        PNS::SKETCH_ROUTER::BoardConventions( m_board.get(), &m_iface, options );
        options.m_boundary = m_board->GetBoardEdgesBoundingBox();
        options.m_guide = aGuide;
        options.m_preferredLayer = m_iface.GetPNSLayerFromBoardLayer( aLayer );

        // No test here should need long; one that finds no way must not sit out the default
        options.m_timeLimitMs = 5000;

        attempt.m_branch.reset( attempt.m_router->Route( m_router.GetWorld(), m_connections ) );
        attempt.m_stats = attempt.m_router->Stats();

        return attempt;
    }

    /// Everything the router's world holds, to tell whether a thrown away branch left a trace
    int WorldItems()
    {
        int count = 0;

        for( BOARD_CONNECTED_ITEM* pad : m_pads )
        {
            std::set<PNS::ITEM*> inNet;

            m_router.GetWorld()->AllItemsInNet( pad->GetNet(), inNet );
            count += (int) inNet.size();
        }

        return count;
    }

    std::unique_ptr<BOARD>                 m_board;
    std::vector<BOARD_CONNECTED_ITEM*>     m_pads;
    PNS::ROUTER                            m_router;
    PNS_KICAD_IFACE_BASE                   m_iface;
    std::unique_ptr<PNS::ROUTING_SETTINGS> m_settings;
    std::vector<PNS::SKETCH_CONNECTION>    m_connections;
};


SHAPE_LINE_CHAIN guideBelow()
{
    SHAPE_LINE_CHAIN guide;
    guide.Append( mm( 8, 8 ) );
    guide.Append( mm( 12, 24 ) );
    guide.Append( mm( 28, 24 ) );
    guide.Append( mm( 32, 8 ) );
    return guide;
}

} // anonymous namespace


BOOST_AUTO_TEST_SUITE( SketchRoutePreview )


/**
 * A preview thrown away leaves nothing behind: the world holds what it held, the board has no
 * track, and the same guide gives the same routes again.
 */
BOOST_AUTO_TEST_CASE( DiscardLeavesWorldAsItWas )
{
    PREVIEW_BOARD pb;
    pb.Start();

    BOOST_REQUIRE_EQUAL( pb.m_connections.size(), 4 );

    const int before = pb.WorldItems();

    PREVIEW_BOARD::ATTEMPT first = pb.Route( guideBelow() );

    BOOST_CHECK_EQUAL( first.m_stats.m_routed, 4 );
    BOOST_REQUIRE( first.m_branch );

    const auto firstSegments = first.Segments();

    BOOST_CHECK( !firstSegments.empty() );

    // While the routes are only shown, the world and the board do not have them
    BOOST_CHECK_EQUAL( pb.WorldItems(), before );
    BOOST_CHECK( pb.m_board->Tracks().empty() );

    first.Discard();

    BOOST_CHECK_EQUAL( pb.WorldItems(), before );
    BOOST_CHECK( pb.m_board->Tracks().empty() );

    // The connections picked before are still good for another go
    PREVIEW_BOARD::ATTEMPT second = pb.Route( guideBelow() );

    BOOST_CHECK_EQUAL( second.m_stats.m_routed, 4 );
    BOOST_CHECK( second.Segments() == firstSegments );
}


/**
 * Drawing the guide again over a preview: another guide, other routes, and the ones before it
 * are no obstacle to them.
 */
BOOST_AUTO_TEST_CASE( NewGuideReplacesPreview )
{
    PREVIEW_BOARD pb;
    pb.Start();

    PREVIEW_BOARD::ATTEMPT below = pb.Route( guideBelow() );

    BOOST_CHECK_EQUAL( below.m_stats.m_routed, 4 );

    const auto belowSegments = below.Segments();

    below.Discard();

    // Straight across, where nothing of the first go may be in the way
    SHAPE_LINE_CHAIN across;
    across.Append( mm( 8, 7.25 ) );
    across.Append( mm( 32, 7.25 ) );

    PREVIEW_BOARD::ATTEMPT direct = pb.Route( across );

    BOOST_CHECK_EQUAL( direct.m_stats.m_routed, 4 );
    BOOST_CHECK_EQUAL( direct.m_stats.m_vias, 0 );
    BOOST_CHECK( direct.Segments() != belowSegments );

    // Nothing of it comes near the bottom of the first guide
    for( const auto& [net, layer, ax, ay, bx, by] : direct.Segments() )
        BOOST_CHECK_LT( std::max( ay, by ), pcbIUScale.mmToIU( 14 ) );

    BOOST_CHECK_LT( direct.m_stats.m_length, below.m_stats.m_length );
}


/**
 * Two previews at once, as when the layer changes while one is on show: each is a branch of
 * its own, and neither sees the other.
 */
BOOST_AUTO_TEST_CASE( PreviewsAreIndependent )
{
    PREVIEW_BOARD pb;
    pb.Start();

    PREVIEW_BOARD::ATTEMPT one = pb.Route( guideBelow() );
    PREVIEW_BOARD::ATTEMPT two = pb.Route( guideBelow() );

    BOOST_CHECK_EQUAL( one.m_stats.m_routed, 4 );
    BOOST_CHECK_EQUAL( two.m_stats.m_routed, 4 );
    BOOST_CHECK( one.Segments() == two.Segments() );

    // Either may go first
    one.Discard();

    BOOST_CHECK_EQUAL( two.Segments().empty(), false );
}


/**
 * What could not be routed is told by its place among the connections asked for, which is how
 * the tool marks it and keeps it picked.
 */
BOOST_AUTO_TEST_CASE( FailuresNameTheirConnections )
{
    PREVIEW_BOARD pb;

    // Walls of another net on both layers, right across the board
    NETINFO_ITEM* wallNet = new NETINFO_ITEM( pb.m_board.get(), wxT( "WALL" ), pb.m_board->GetNetCount() );
    pb.m_board->Add( wallNet );

    for( PCB_LAYER_ID layer : { F_Cu, B_Cu } )
    {
        PCB_TRACK* wall = new PCB_TRACK( pb.m_board.get() );
        wall->SetStart( mm( 20, 0 ) );
        wall->SetEnd( mm( 20, 30 ) );
        wall->SetLayer( layer );
        wall->SetWidth( pcbIUScale.mmToIU( 1.0 ) );
        wall->SetNet( wallNet );
        pb.m_board->Add( wall );
    }

    pb.Start();

    BOOST_REQUIRE_EQUAL( pb.m_connections.size(), 4 );

    PREVIEW_BOARD::ATTEMPT attempt = pb.Route( SHAPE_LINE_CHAIN() );

    BOOST_CHECK_EQUAL( attempt.m_stats.m_routed, 0 );
    BOOST_CHECK_EQUAL( attempt.m_stats.m_connections, 4 );

    std::vector<int> failed = attempt.m_stats.m_failed;
    std::sort( failed.begin(), failed.end() );

    const std::vector<int> all = { 0, 1, 2, 3 };
    BOOST_CHECK_EQUAL_COLLECTIONS( failed.begin(), failed.end(), all.begin(), all.end() );

    // Nothing to show, and nothing to accept
    BOOST_CHECK( attempt.Segments().empty() );
}


BOOST_AUTO_TEST_SUITE_END()
