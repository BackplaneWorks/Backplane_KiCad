// SPDX-License-Identifier: GPL-3.0-or-later
#include <api/api_handler_pcb.h>
#include <api/backplane/rigid_flex.pb.h>
#include <board.h>
#include <board_structure.h>
#include <drc/board_structure_checks.h>
#include <drc/drc_item.h>
#include <3d_viewer/eda_3d_viewer_frame.h>
#include <dialogs/appearance_controls_3D.h>
#include <3d_viewer/eda_3d_viewer_settings.h>
#include <pcb_edit_frame.h>

using namespace kiapi::backplane::rigid_flex;

void API_HANDLER_PCB::registerRigidFlexHandlers()
{
    registerHandler<GetRigidFlexState, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<GetRigidFlexState> );
    registerHandler<SetRigidFlexEnabled, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<SetRigidFlexEnabled> );
    registerHandler<ListStackupZones, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<ListStackupZones> );
    registerHandler<CreateStackupZone, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<CreateStackupZone> );
    registerHandler<UpdateStackupZone, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<UpdateStackupZone> );
    registerHandler<DeleteStackupZone, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<DeleteStackupZone> );
    registerHandler<ListBendLines, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<ListBendLines> );
    registerHandler<CreateBendLine, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<CreateBendLine> );
    registerHandler<UpdateBendLine, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<UpdateBendLine> );
    registerHandler<DeleteBendLine, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<DeleteBendLine> );
    registerHandler<SetFoldPreview, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<SetFoldPreview> );
    registerHandler<RunRigidFlexDrc, RigidFlexResponse>( &API_HANDLER_PCB::handleRigidFlex<RunRigidFlexDrc> );
}

namespace
{
using Kind = BOARD_STRUCTURE_STACK_KIND;
constexpr char disabled[] = "disabled_structure";

void require( bool ok, const std::string& error )
{
    if( !ok )
        throw std::invalid_argument( error );
}

int nm( double mm )
{
    require( std::abs( mm ) <= 2147, "Out of range dimension" );
    return KiROUND( mm * 1e6 );
}

VECTOR2I point( const Point& p )
{
    return { nm( p.x_mm() ), nm( p.y_mm() ) };
}

void writePoint( Point* out, const VECTOR2I& p )
{
    out->set_x_mm( p.x * 1e-6 );
    out->set_y_mm( p.y * 1e-6 );
}

template <typename V>
auto findId( V& records, const std::string& id )
{
    return std::find_if( records.begin(), records.end(),
                         [&]( const auto& r )
                         {
                             return r.id == id;
                         } );
}

template <typename V>
auto& edit( V& records, const std::string& id, bool create )
{
    require( !id.empty(), "An id is required" );
    auto it = findId( records, id );
    if( !create )
    {
        require( it != records.end(), "Unknown id: " + id );
        return *it;
    }
    require( it == records.end(), "Duplicate id: " + id );
    records.emplace_back();
    records.back().id = id;
    return records.back();
}

void shape( BOARD_STRUCTURE_POLYGON& poly, const StackupZone& z )
{
    if( z.outline_size() )
    {
        poly.outline.clear();
        for( const auto& p : z.outline() )
            poly.outline.push_back( point( p ) );
    }
}

void physicalStack( BOARD_STRUCTURE_STACK& stack, const StackupZone& z )
{
    // A mask alone is a routing stack. Physical layers carry the dielectric
    // sequence and explicit material thicknesses. Never change a shared preset.
    auto mask = stack.copper_layers;
    if( z.copper_layers_size() )
        mask.assign( z.copper_layers().begin(), z.copper_layers().end() );
    if( !z.layers_size() && !z.has_thickness_mm() && !z.copper_layers_size() )
        return;
    stack.materials.clear();
    stack.layers.clear();
    stack.copper_layers.clear();
    int64_t offset = 0;
    auto    add = [&]( int copper, std::string material, int thickness, double er, double loss )
    {
        BOARD_STRUCTURE_MATERIAL m;
        m.id = "layer-" + std::to_string( stack.layers.size() );
        m.material = material;
        m.category = copper == -1 ? "dielectric" : "copper";
        m.thickness_nm = thickness;
        m.dielectric_constant = er;
        m.loss_tangent = loss;
        stack.materials.push_back( m );
        stack.layers.push_back( { m.id, copper, offset } );
        offset += thickness;
        if( copper != -1 )
            stack.copper_layers.push_back( copper );
    };
    if( z.layers_size() )
    {
        for( const auto& l : z.layers() )
            add( l.has_copper_layer() ? l.copper_layer() : -1, l.material(), nm( l.thickness_mm() ), l.epsilon_r(),
                 l.loss_tangent() );
        require( !z.copper_layers_size() || mask == stack.copper_layers, "Layer mask mismatch" );
        require( !z.has_thickness_mm() || nm( z.thickness_mm() ) == offset, "Layer thickness mismatch" );
    }
    else if( z.has_thickness_mm() )
    {
        // Compact stack shorthand: 18 um copper, remaining thickness split between foils.
        require( !mask.empty() && mask.size() <= 32, "Specify 1..32 copper layers" );
        require( z.thickness_mm() > 0, "Specify a positive stack thickness" );
        int remaining = nm( z.thickness_mm() ) - 18000 * int( mask.size() );
        int gaps = std::max( 1, int( mask.size() ) - 1 );
        require( remaining >= gaps, "Thickness too small for 18 um copper. Supply explicit layers." );
        for( int layer : mask )
        {
            add( layer, "Cu", 18000, 0, 0 );
            if( gaps )
            {
                int t = remaining / gaps;
                add( -1, z.has_material() ? z.material() : ( stack.kind == Kind::FLEX ? "Polyimide" : "FR4" ), t, 0,
                     0 );
                remaining -= t;
                --gaps;
            }
        }
    }
    else
        stack.copper_layers = mask;
}

std::string zoneKind( const BOARD_STRUCTURE& s, const std::string& id )
{
    if( findId( s.stiffeners, id ) != s.stiffeners.end() )
        return "stiffener";
    if( findId( s.coverlays, id ) != s.coverlays.end() )
        return "coverlay";
    auto it = findId( s.regions, id );
    if( it == s.regions.end() )
        return {};
    const auto* stack = s.StackForRegion( *it );
    return stack && stack->kind == Kind::FLEX ? "flex" : "rigid";
}

void editZone( BOARD_STRUCTURE& s, const StackupZone& z, bool create )
{
    const auto old = zoneKind( s, z.id() );
    require( old.empty() == create, create ? "Duplicate zone" : "Unknown zone" );
    auto kind = z.has_kind() ? z.kind() : old;
    if( kind == "stiffener" || kind == "coverlay" )
    {
        auto overlay = [&]( auto& record, BOARD_STRUCTURE_POLYGON& poly )
        {
            shape( poly, z );
            if( z.has_region_id() )
                record.region_id = z.region_id();
            if( z.has_top() )
                record.top = z.top();
            if( z.has_material() )
                record.material = z.material();
            if( z.has_thickness_mm() )
                record.thickness_nm = nm( z.thickness_mm() );
        };
        if( kind == "stiffener" )
        {
            auto& r = edit( s.stiffeners, z.id(), create );
            overlay( r, r.shape );
        }
        else
        {
            auto& r = edit( s.coverlays, z.id(), create );
            overlay( r, r.coverage );
        }
        if( z.has_name() )
        {
            auto json = s.ToJson();
            for( auto& item : json[kind + "s"] )
                if( item["id"] == z.id() )
                    item["name"] = z.name();
            s.FromJson( json );
        }
        return;
    }
    require( kind == "rigid" || kind == "flex", "Expected rigid, flex, stiffener or coverlay" );
    auto& r = edit( s.regions, z.id(), create );
    if( z.has_name() )
        r.name = z.name();
    shape( r.shape, z );
    if( !z.stack_id().empty() )
        r.stack_id = z.stack_id();
    auto it = findId( s.stacks, r.stack_id );
    bool define = z.has_thickness_mm() || z.layers_size() || z.copper_layers_size();
    if( !define && !z.stack_id().empty() )
    {
        require( it != s.stacks.end() && ( !z.has_kind() || ( it->kind == Kind::FLEX ) == ( kind == "flex" ) ),
                 "Missing or incompatible stack preset" );
        return;
    }
    if( !create && !define && kind == old )
        return;
    BOARD_STRUCTURE_STACK stack;
    if( it != s.stacks.end() )
        stack = *it;
    stack.kind = kind == "flex" ? Kind::FLEX : Kind::RIGID;
    const auto owned = "zone:" + z.id();
    stack.id = owned;
    stack.name = r.name;
    physicalStack( stack, z );
    auto target = findId( s.stacks, owned );
    if( target == s.stacks.end() )
        s.stacks.push_back( stack );
    else
    {
        require( r.stack_id == owned
                         && std::count_if( s.regions.begin(), s.regions.end(),
                                           [&]( const auto& a )
                                           {
                                               return a.stack_id == owned;
                                           } )
                                    == 1,
                 "Stack preset already in use" );
        *target = stack;
    }
    r.stack_id = owned;
}

void deleteZone( BOARD_STRUCTURE& s, const std::string& id )
{
    const auto kind = zoneKind( s, id );
    require( !kind.empty(), "Unknown zone" );
    auto matches = [&]( const auto& a )
    {
        return a.id == id;
    };
    if( kind == "stiffener" )
        std::erase_if( s.stiffeners, matches );
    else if( kind == "coverlay" )
        std::erase_if( s.coverlays, matches );
    else
    {
        const auto key = findId( s.regions, id )->stack_id;
        std::erase_if( s.regions, matches );
        std::erase_if( s.region_seeds,
                       [&]( const auto& a )
                       {
                           return a.region_id == id;
                       } );
        if( key == "zone:" + id
            && std::none_of( s.regions.begin(), s.regions.end(),
                             [&]( const auto& a )
                             {
                                 return a.stack_id == key;
                             } ) )
            std::erase_if( s.stacks,
                           [&]( const auto& a )
                           {
                               return a.id == key;
                           } );
    }
}

void editBend( BOARD_STRUCTURE& s, const BendLine& b, bool create )
{
    require( !create || ( b.has_start() && b.has_end() && b.has_angle_deg() ), "Missing bend endpoints or angle" );
    auto& r = edit( s.bends, b.id(), create );
    if( b.has_region_id() )
        r.region_id = b.region_id();
    if( b.has_start() )
        r.start = point( b.start() );
    if( b.has_end() )
        r.end = point( b.end() );
    if( b.has_angle_deg() )
        r.angle_degrees = b.angle_deg();
    if( b.has_radius_mm() )
        r.inner_radius_mm = b.radius_mm();
    if( b.has_neutral_axis_mm() )
        r.neutral_axis_offset_mm = b.neutral_axis_mm();
    if( b.has_moving_side_left() )
        r.moving_side_left = b.moving_side_left();
    if( b.has_sequence() )
        r.sequence = b.sequence();
    else if( create )
        for( const auto& other : s.bends )
            if( &other != &r && other.sequence >= r.sequence )
            {
                require( other.sequence < INT_MAX, "Bend sequence exhausted" );
                r.sequence = other.sequence + 1;
            }
}

void checkDrc( BOARD* board, const RunRigidFlexDrc& req, RigidFlexResponse& out )
{
    require( std::isfinite( req.min_radius_mm() ) && req.min_radius_mm() >= 0, "Invalid minimum radius" );
    CheckBoardStructure( board,
                         [&]( int code, const wxString& message, const VECTOR2I& pos, BOARD_ITEM* first,
                              BOARD_ITEM* second, PCB_LAYER_ID layer )
                         {
                             auto* v = out.add_violations();
                             v->set_code( DRC_ITEM::Create( code )->GetSettingsKey().ToStdString() );
                             v->set_message( message.ToUTF8().data() );
                             v->set_layer( layer );
                             writePoint( v->mutable_position(), pos );
                             for( const auto* item : { first, second } )
                                 if( item )
                                     v->add_item_ids( item->m_Uuid.AsString().ToStdString() );
                         } );
    const auto& s = board->GetBoardStructure();
    for( const auto& b : s.bends )
    {
        double min = req.has_min_radius_mm() ? req.min_radius_mm() : s.BendStackThicknessMm( b );
        if( b.inner_radius_mm >= min )
            continue;
        auto* v = out.add_violations();
        v->set_code( "flex_min_bend_radius" );
        v->set_message( b.id + " below minimum radius " + std::to_string( min ) + " mm" );
        v->add_item_ids( b.id );
        writePoint( v->mutable_position(), b.start );
    }
}
} // namespace

RigidFlexResponse API_HANDLER_PCB::rigidFlexState()
{
    const auto&       s = board()->GetBoardStructure();
    RigidFlexResponse out;
    out.set_enabled( !s.Empty() && !s.unknown.contains( disabled ) );
    if( auto* viewer = frame() ? frame()->GetOur3DViewerFrame() : nullptr )
    {
        out.set_viewer_open( true );
        auto& adapter = viewer->GetAdapter();
        m_folded = adapter.GetFoldedView();
        m_foldFraction = adapter.GetFoldFraction();
        m_bendFractions = adapter.GetBendFractions();
    }
    out.set_folded( m_folded && !s.bends.empty() );
    out.set_fraction( m_foldFraction );

    auto zone = [&]( const std::string& id, const std::string& kind, const BOARD_STRUCTURE_POLYGON& poly )
    {
        auto* z = out.add_zones();
        z->set_id( id );
        z->set_kind( kind );
        for( const auto& p : poly.outline )
            writePoint( z->add_outline(), p );
        return z;
    };
    for( const auto& r : s.regions )
    {
        auto* z = zone( r.id, zoneKind( s, r.id ), r.shape );
        z->set_name( r.name );
        z->set_stack_id( r.stack_id );
        if( auto* stack = s.StackForRegion( r ) )
        {
            for( int l : stack->copper_layers )
                z->add_copper_layers( l );
            z->set_thickness_mm( s.StackThicknessMm( *stack ) );
            for( const auto& layer : stack->layers )
            {
                auto it = findId( stack->materials, layer.material_id );
                if( it == stack->materials.end() )
                    continue;
                auto* l = z->add_layers();
                l->set_material( it->material );
                l->set_thickness_mm( it->thickness_nm * 1e-6 );
                l->set_epsilon_r( it->dielectric_constant );
                l->set_loss_tangent( it->loss_tangent );
                if( layer.global_copper_layer != -1 )
                    l->set_copper_layer( layer.global_copper_layer );
            }
        }
    }
    const auto json = s.ToJson();
    auto       overlay = [&]( const auto& record, const std::string& kind, const BOARD_STRUCTURE_POLYGON& poly )
    {
        auto* z = zone( record.id, kind, poly );
        z->set_region_id( record.region_id );
        z->set_top( record.top );
        z->set_thickness_mm( record.thickness_nm * 1e-6 );
        z->set_material( record.material );
        for( const auto& item : json.at( kind + "s" ) )
            if( item["id"] == record.id && item.contains( "name" ) && item["name"].is_string() )
                z->set_name( item["name"].template get<std::string>() );
    };
    for( const auto& r : s.stiffeners )
        overlay( r, "stiffener", r.shape );
    for( const auto& r : s.coverlays )
        overlay( r, "coverlay", r.coverage );
    for( const auto& r : s.bends )
    {
        auto* b = out.add_bends();
        b->set_id( r.id );
        b->set_region_id( r.region_id );
        writePoint( b->mutable_start(), r.start );
        writePoint( b->mutable_end(), r.end );
        b->set_angle_deg( r.angle_degrees );
        b->set_radius_mm( r.inner_radius_mm );
        b->set_moving_side_left( r.moving_side_left );
        b->set_neutral_axis_mm( r.neutral_axis_offset_mm );
        b->set_sequence( r.sequence );
        double f = m_bendFractions.contains( r.id ) ? m_bendFractions.at( r.id ) : m_foldFraction;
        b->set_preview_angle_deg( m_folded ? f * r.angle_degrees : 0.0 );
    }
    return out;
}

template <typename T>
HANDLER_RESULT<RigidFlexResponse> API_HANDLER_PCB::handleRigidFlex( const HANDLER_CONTEXT<T>& ctx )
{
    const auto& req = ctx.Request;
    if( auto busy = checkForBusy() )
        return tl::unexpected( *busy );
    if( auto valid = validateDocument( req.board() ); !valid )
        return tl::unexpected( valid.error() );
    try
    {
        if constexpr( std::is_same_v<T, GetRigidFlexState> || std::is_same_v<T, ListStackupZones>
                      || std::is_same_v<T, ListBendLines> )
            return rigidFlexState();
        if constexpr( std::is_same_v<T, RunRigidFlexDrc> )
        {
            auto out = rigidFlexState();
            checkDrc( board(), req, out );
            return out;
        }
        auto next = board()->GetBoardStructure();
        if constexpr( std::is_same_v<T, SetFoldPreview> )
        {
            auto   state = rigidFlexState();
            auto   overrides = m_bendFractions;
            double fraction = m_foldFraction;
            bool   folded = req.has_folded() ? req.folded() : true;
            require( !folded || !next.bends.empty(), "No bends to preview" );
            require( !req.has_fraction() || !req.has_angle_deg(), "Specify a fraction or an angle" );
            if( req.bend_id().empty() )
            {
                require( !req.has_angle_deg(), "An angle requires a bend id" );
                if( req.has_fraction() )
                {
                    require( req.fraction() >= 0 && req.fraction() <= 1, "Fraction outside 0..1" );
                    fraction = req.fraction();
                    overrides.clear();
                }
            }
            else
            {
                auto it = findId( next.bends, req.bend_id() );
                require( it != next.bends.end(), "Unknown bend" );
                double f = req.has_fraction() ? req.fraction() : 1.0;
                if( req.has_angle_deg() )
                {
                    require( it->angle_degrees != 0, "Zero target angle" );
                    f = req.angle_deg() / it->angle_degrees;
                }
                require( f >= 0 && f <= 1, "Angle outside the developed-to-folded range" );
                overrides[it->id] = req.has_folded() && !req.folded() ? 0.0 : f;
                folded = true;
            }
            if( frame() && ( state.viewer_open() || req.open_if_needed() ) )
            {
                if( !state.viewer_open() )
                    frame()->CreateAndShow3D_Frame();
                auto* viewer = frame()->GetOur3DViewerFrame();
                require( viewer && viewer->GetAdapter().m_Cfg->m_Render.engine == RENDER_ENGINE::OPENGL,
                         "Fold preview requires an OpenGL viewer" );
                auto& adapter = viewer->GetAdapter();
                adapter.SetBoard( board() );
                adapter.SetConstructionView( true );
                adapter.SetFoldedView( folded );
                adapter.SetFoldFraction( fraction );
                adapter.SetBendFractions( overrides );
                viewer->GetAppearanceManager()->UpdateLayerCtls();
                viewer->ReloadRequest();
                viewer->Redraw();
            }
            m_folded = folded;
            m_foldFraction = fraction;
            m_bendFractions = overrides;
            return rigidFlexState();
        }

        if( currentHolds().Active() )
        {
            ApiResponseStatus busy;
            busy.set_status( ApiStatusCode::AS_BUSY );
            busy.set_error_message( "Board construction held by the editor" );
            return tl::unexpected( busy );
        }
        require( !frame() || !frame()->IsContentReadOnly(), "Board is read-only" );
        require( m_activeClients.empty(), "Construction edits require a separate undo transaction" );
        if constexpr( std::is_same_v<T, SetRigidFlexEnabled> )
        {
            require( req.has_enabled(), "Specify enabled" );
            if( req.enabled() )
            {
                if( next.unknown.contains( disabled ) )
                {
                    auto saved = next.unknown.at( disabled );
                    next.unknown.erase( disabled );
                    require( next.Empty() && next.rules == BOARD_STRUCTURE_RULES(),
                             "New construction conflicts with disabled data" );
                    next.FromJson( saved );
                }
                if( next.Empty() )
                    next.unknown["rigid_flex_enabled"] = true;
            }
            else if( !next.Empty() && !next.unknown.contains( disabled ) )
            {
                auto saved = next.ToJson();
                next.Clear();
                next.unknown[disabled] = saved;
            }
        }
        else
            require( !next.unknown.contains( disabled ), "Enable rigid-flex before editing" );

        if constexpr( std::is_same_v<T, CreateStackupZone> || std::is_same_v<T, UpdateStackupZone> )
            editZone( next, req.zone(), std::is_same_v<T, CreateStackupZone> );
        if constexpr( std::is_same_v<T, DeleteStackupZone> )
            deleteZone( next, req.id() );
        if constexpr( std::is_same_v<T, CreateBendLine> || std::is_same_v<T, UpdateBendLine> )
            editBend( next, req.bend(), std::is_same_v<T, CreateBendLine> );
        if constexpr( std::is_same_v<T, DeleteBendLine> )
        {
            auto it = findId( next.bends, req.id() );
            require( it != next.bends.end(), "Unknown bend" );
            next.bends.erase( it );
        }
        // Reuse the canonical validator, GUI undo snapshot and headless modified flag.
        kiapi::backplane::SetBoardStructure set;
        *set.mutable_board() = req.board();
        set.set_json( next.ToJson().dump() );
        auto result = handleSetBoardStructure( { ctx.ClientName, set } );
        if( !result )
            return tl::unexpected( result.error() );
        std::erase_if( m_bendFractions,
                       [&]( const auto& entry )
                       {
                           return findId( next.bends, entry.first ) == next.bends.end();
                       } );
        if( next.bends.empty() )
            m_folded = false;
        if( auto* viewer = frame() ? frame()->GetOur3DViewerFrame() : nullptr )
        {
            viewer->GetAdapter().SetBendFractions( m_bendFractions );
            if( next.bends.empty() )
                viewer->GetAdapter().SetFoldedView( false );
            viewer->GetAppearanceManager()->UpdateLayerCtls();
        }
        return rigidFlexState();
    }
    catch( const std::exception& e )
    {
        ApiResponseStatus status;
        status.set_status( ApiStatusCode::AS_BAD_REQUEST );
        status.set_error_message( e.what() );
        return tl::unexpected( status );
    }
}
