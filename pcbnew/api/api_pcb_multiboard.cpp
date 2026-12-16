// SPDX-License-Identifier: GPL-3.0-or-later
#include <api/api_handler_pcb.h>
#include <api/backplane/multiboard.pb.h>
#include <board.h>
#include <board_commit.h>
#include <footprint.h>
#include <pad.h>
#include <netinfo.h>
#include <Standard_Failure.hxx>
#include <kiway_player.h>
#include <multiboard/mb_editor.h>
#include <multiboard/mb_assembly_solver.h>
#include <multiboard/mb_eco.h>
#include <multiboard/mb_erc.h>
#include <multiboard/mb_occt.h>
#include <set>
#include <pcb_edit_frame.h>

using namespace kiapi::backplane::assembly;

void API_HANDLER_PCB::registerMultiBoardHandlers()
{
    registerHandler<ApplyMultiBoardEco, MultiBoardResponse>( &API_HANDLER_PCB::handleMultiBoard<ApplyMultiBoardEco> );
    registerHandler<GetMultiBoard, MultiBoardResponse>( &API_HANDLER_PCB::handleMultiBoard<GetMultiBoard> );
    registerHandler<OpenMultiBoardEditor, MultiBoardResponse>(
            &API_HANDLER_PCB::handleMultiBoard<OpenMultiBoardEditor> );
    registerHandler<EditMultiBoard, MultiBoardResponse>( &API_HANDLER_PCB::handleMultiBoard<EditMultiBoard> );
    registerHandler<ValidateMultiBoard, MultiBoardResponse>( &API_HANDLER_PCB::handleMultiBoard<ValidateMultiBoard> );
}

namespace
{
using namespace MULTIBOARD;
namespace fs = std::filesystem;

void check( bool valid, const std::string& error )
{
    if( !valid )
        throw std::invalid_argument( error );
}

template <typename T>
const auto& key( const T& r )
{
    if constexpr( std::is_same_v<T, MB_PIN> )
        return r.number;
    else if constexpr( std::is_same_v<T, MB_BOARD_ENTRY> )
        return r.reference;
    else
        return r.id;
}

template <typename T>
void uniqueKeys( const std::vector<T>& records )
{
    std::set<std::string> keys;
    for( const auto& r : records )
        check( !key( r ).empty() && keys.insert( key( r ) ).second, "Missing or duplicate key: " + key( r ) );
}

template <typename T>
void change( std::vector<T>& records, const Edit& e, const std::vector<T>& parsed )
{
    check( !e.id().empty(), "Specify the record id" );
    auto it = std::find_if( records.begin(), records.end(),
                            [&]( const T& r )
                            {
                                return key( r ) == e.id();
                            } );
    check( ( it == records.end() ) == ( e.action() == "create" ), "Unknown or duplicate id: " + e.id() );
    if( e.action() == "delete" )
    {
        records.erase( it );
        return;
    }
    check( parsed.size() == 1 && key( parsed.front() ) == e.id(), "Expected one record matching id" );
    if( e.action() == "create" )
        records.push_back( parsed.front() );
    else if( e.action() == "update" )
        *it = parsed.front();
    else
        throw std::invalid_argument( "Invalid edit action" );
}

const MB_BOARD_ENTRY& entry( const MB_SCHEMATIC& sch, const std::string& id, const std::string& ref )
{
    auto* mod = sch.FindModule( id );
    auto* result = mod ? mod->FindEntry( ref ) : nullptr;
    check( result, "Unknown endpoint " + id + "." + ref );
    return *result;
}

void verify( const MB_SCHEMATIC& sch )
{
    uniqueKeys( sch.modules );
    uniqueKeys( sch.connections );
    for( const auto& module : sch.modules )
    {
        uniqueKeys( module.entries );
        for( const auto& item : module.entries )
            uniqueKeys( item.pins );
    }
    for( const auto& c : sch.connections )
    {
        const auto& from = entry( sch, c.from_module, c.from_entry );
        const auto& to = entry( sch, c.to_module, c.to_entry );
        for( const auto& m : c.pin_mappings )
            check( ( m.from_pin.empty() || from.FindPin( m.from_pin ) )
                           && ( m.to_pin.empty() || to.FindPin( m.to_pin ) ),
                   "Dangling pin mapping in " + c.id );
    }
}

void verify( const MB_ASSEMBLY& assembly )
{
    uniqueKeys( assembly.instances );
    uniqueKeys( assembly.mates );
    for( const auto& m : assembly.mates )
        check( assembly.FindInstance( m.from_instance ) && assembly.FindInstance( m.to_instance ),
               "Dangling mate: " + m.id );
}

void applyEdit( MB_SCHEMATIC& sch, const Edit& e )
{
    if( e.kind() == "module" && e.action() == "discover" )
    {
        check( !e.record().empty(), "Missing child path" );
        sch.modules.push_back( DiscoverChildModule( sch.ResolvePath( e.record() ), sch.base_dir, e.id() ) );
        return;
    }
    if( e.kind() == "connection" )
    {
        if( e.action() == "swap" )
            return check( SwapConnectionPins( sch, e.id(), e.row_a(), e.row_b() ), "Cannot swap pins" );
        if( e.action() == "reverse" )
            return check( ReverseConnectionPinout( sch, e.id() ), "Cannot reverse pins" );
        if( e.action() == "auto_map" )
        {
            auto* c = sch.FindConnection( e.id() );
            check( c, "Unknown connection" );
            c->pin_mappings = AutoMapEntryPins( entry( sch, c->from_module, c->from_entry ),
                                                entry( sch, c->to_module, c->to_entry ) );
            return;
        }
    }
    // Parse fragments with the editor codec, including quoting and electrical types.
    auto record = e.record();
    if( e.kind() == "pin" )
        record = "(entry J " + record + ")";
    if( e.kind() == "pin" || e.kind() == "entry" )
        record = "(module M " + record + ")";
    auto parsed = MB_SCHEMATIC::FromSExpr( "(kicad_mbsch " + record + ")" );
    if( e.kind() == "module" )
        change( sch.modules, e, parsed.modules );
    else if( e.kind() == "connection" )
        change( sch.connections, e, parsed.connections );
    else
    {
        auto* mod = sch.FindModule( e.module_id() );
        check( mod, "Unknown parent module" );
        const auto& entries = parsed.modules.at( 0 ).entries;
        if( e.kind() == "entry" )
            change( mod->entries, e, entries );
        else if( e.kind() == "pin" )
        {
            auto* parent = mod->FindEntry( e.entry() );
            check( parent, "Unknown parent entry" );
            change( parent->pins, e, entries.at( 0 ).pins );
        }
        else
            throw std::invalid_argument( "Unknown schematic record" );
    }
}

void applyEdit( MB_ASSEMBLY& assembly, const Edit& e )
{
    if( e.action() == "resolve" )
    {
        verify( assembly );
        std::vector<std::string> errors;
        if( !ResolveConnectorMates( assembly, errors ) )
            throw std::invalid_argument( errors.empty() ? "Cannot resolve mates" : errors.front() );
        return;
    }
    auto parsed = MB_ASSEMBLY::FromSExpr( "(kicad_mbasm " + e.record() + ")" );
    if( e.kind() == "instance" )
        change( assembly.instances, e, parsed.instances );
    else if( e.kind() == "mate" )
        change( assembly.mates, e, parsed.mates );
    else
        throw std::invalid_argument( "Unknown assembly record" );
}

void validate( MB_SCHEMATIC& sch, const ValidateMultiBoard&, MultiBoardResponse& out )
{
    auto issues = RunCrossBoardErc( sch, true );
    out.set_erc_json( FormatErcReportJson( sch, issues ) );
    out.set_import_diff_json( FormatEcoActionsJson( ComputeImportEco( sch ) ) );
    out.set_push_diff_json( FormatEcoActionsJson( ComputePushEco( sch ) ) );
    out.set_netlist_json( FormatSystemNetlistJson( sch, BuildSystemNetlist( sch ) ) );
    out.set_bom_json( FormatBomJson( BuildMultiBoardBom( sch ) ) );
}

void validate( MB_ASSEMBLY& assembly, const ValidateMultiBoard& req, MultiBoardResponse& out )
{
    check( std::isfinite( req.min_clearance_mm() ) && req.min_clearance_mm() >= 0, "Invalid clearance" );
    std::map<std::string, MB_PCB_GEOMETRY> geometry;
    for( const auto& inst : assembly.instances )
    {
        auto& board = geometry[inst.id];
        board = ExtractPcbGeometry( assembly.ResolvePath( inst.pcb_path ) );
        check( board.valid, "Collision check incomplete for " + inst.id );
    }
    // Contact uses the same STEP solids as MB_ASM_FRAME. A positive
    // clearance requests the conservative envelope test instead.
    const auto hits = req.min_clearance_mm() > 0 ? CheckAssemblyInterferences( assembly, req.min_clearance_mm() )
                                                 : RunPartLevelOcctCollisions( assembly, geometry );
    for( const auto& hit : hits )
    {
        auto* c = out.add_collisions();
        c->set_first_instance( hit.first_instance );
        c->set_second_instance( hit.second_instance );
        c->set_first_component( hit.first_component );
        c->set_second_component( hit.second_component );
        c->set_clearance_mm( hit.clearance_mm );
    }
    if( assembly.schematic_path.empty() )
        return;
    auto sch = MB_SCHEMATIC::Load( assembly.ResolvePath( assembly.schematic_path ) );
    for( const auto& p : VerifyMatedPinAlignment( sch, assembly ) )
    {
        auto* a = out.add_alignment();
        a->set_mate_id( p.mate_id );
        a->set_from_pin( p.from_pin );
        a->set_to_pin( p.to_pin );
        a->set_lateral_error_mm( p.lateral_error_mm );
        a->set_z_gap_mm( p.z_gap_mm );
        a->set_aligned( p.aligned );
    }
}

// Recompute the preview before interpreting its positional action IDs. A
// push must go through BOARD_COMMIT rather than the file-based GUI updater.
std::vector<MB_ECO_ACTION> selectedActions( const ApplyMultiBoardEco& req, const MB_SCHEMATIC& sch )
{
    auto actions = req.push_to_board() ? ComputePushEco( sch ) : ComputeImportEco( sch );
    check( req.expected_diff_json() == FormatEcoActionsJson( actions ), "Stale ECO preview" );
    std::set<std::string> ids( req.action_ids().begin(), req.action_ids().end() );
    check( !ids.empty(), "Select ECO action IDs" );
    std::erase_if( actions,
                   [&]( auto& a )
                   {
                       return !ids.erase( a.id );
                   } );
    check( ids.empty(), "Unknown ECO action ID" );
    for( auto& a : actions )
        a.enabled = true;
    return actions;
}

struct PAD_UPDATES
{
    std::map<PAD*, NETINFO_ITEM*>                     pads;
    std::map<wxString, std::unique_ptr<NETINFO_ITEM>> nets;
    std::set<FOOTPRINT*>                              footprints;

    void prepare( BOARD* board, const MB_SCHEMATIC& sch, const MB_ECO_ACTION& action )
    {
        auto* mod = sch.FindModule( action.module_id );
        check( mod && fs::equivalent( sch.ResolvePath( mod->pcb_path ), board->GetFileName().ToStdString() ),
               "Target the open child PCB for every selected action" );
        auto dot = action.target.rfind( '.' );
        check( dot != std::string::npos, "Missing pin number" );
        auto  ref = wxString::FromUTF8( action.target.substr( 0, dot ) );
        auto  pin = wxString::FromUTF8( action.target.substr( dot + 1 ) );
        auto* fp = board->FindFootprintByReference( ref );
        check( fp && !fp->IsLocked(), "Missing or locked connector" );
        auto  name = wxString::FromUTF8( action.new_value );
        auto* net = board->FindNet( name );
        if( !net )
        {
            if( !nets.contains( name ) )
                nets[name] = std::make_unique<NETINFO_ITEM>( board, name );
            net = nets.at( name ).get();
        }
        bool found = false;
        for( auto* pad : fp->Pads() )
        {
            if( pad->GetNumber() != pin )
                continue;
            auto old = pad->GetNetname();
            check( !pad->IsLocked() && ( old.empty() ? "(unconnected)" : old.ToStdString() ) == action.old_value,
                   "Locked or changed pad: " + action.target );
            check( pads.emplace( pad, net ).second, "Duplicate ECO target: " + action.target );
            found = true;
        }
        check( found, "Missing pad: " + action.target );
        footprints.insert( fp );
    }
};

template <typename Model, typename Request>
MultiBoardResponse processModel( const Request& req, const fs::path& path, MB_EDITOR* editor )
{
    MultiBoardResponse out;
    Model              model;
    std::string        source;
    if constexpr( requires { req.source(); } )
        source = req.source();
    if( source.empty() && editor )
        source = editor->CurrentSource();
    model = source.empty() ? Model::Load( path ) : Model::FromSExpr( source );
    model.base_dir = path.parent_path();
    if constexpr( std::is_same_v<Request, EditMultiBoard> )
    {
        if( !req.expected_source().empty() )
            check( req.expected_source() == ( editor ? editor->CurrentSource() : Model::Load( path ).ToSExpr() ),
                   "Multi-board document has changed" );
        for( const auto& e : req.edits() )
            applyEdit( model, e );
        verify( model );
        if( req.save() )
        {
            check( !editor || !editor->HasUnsavedChanges(), "Editor contains unsaved changes" );
            model.Save( path );
            if( editor )
                check( editor->ReloadSavedSource(), "Saved, but editor reload failed" );
        }
    }
    if constexpr( std::is_same_v<Request, ValidateMultiBoard> )
        validate( model, req, out );
    out.set_source( model.ToSExpr() );
    if constexpr( std::is_same_v<Model, MB_ASSEMBLY> )
        out.set_manifest_json( ToAssemblyManifestJson( model ) );
    return out;
}
} // namespace

template <typename T>
HANDLER_RESULT<MultiBoardResponse> API_HANDLER_PCB::handleMultiBoard( const HANDLER_CONTEXT<T>& ctx )
{
    const auto& req = ctx.Request;
    if( auto busy = checkForBusy() )
        return tl::unexpected( *busy );
    if( auto doc = validateDocument( req.board() ); !doc )
        return tl::unexpected( doc.error() );
    try
    {
        constexpr bool open = std::is_same_v<T, OpenMultiBoardEditor>;
        if constexpr( open )
            if( auto err = checkForHeadless( "OpenMultiBoardEditor" ) )
                return tl::unexpected( *err );
        auto path = std::filesystem::absolute( req.path() );
        bool sch = path.extension() == ".kicad_mbsch";
        check( sch || path.extension() == ".kicad_mbasm", "Expected .kicad_mbsch or .kicad_mbasm" );
        auto  type = sch ? FRAME_MULTIBOARD_SCH : FRAME_MULTIBOARD_ASM;
        auto* player = frame() ? frame()->Kiway().Player( type, false ) : nullptr;
        auto* editor = dynamic_cast<MULTIBOARD::MB_EDITOR*>( player );
        if( player )
        {
            check( editor, "Incompatible multi-board editor" );
            std::error_code ec;
            if( !std::filesystem::equivalent( player->GetCurrentFileName().ToStdString(), path, ec ) )
            {
                if( open )
                    check( !editor->HasUnsavedChanges(), "Editor contains unsaved changes" );
                editor = nullptr;
            }
        }
        if constexpr( std::is_same_v<T, EditMultiBoard> )
            if( req.save() )
                check( !currentHolds().Active() && m_activeClients.empty(), "Editor is busy" );

        if constexpr( std::is_same_v<T, ApplyMultiBoardEco> )
        {
            check( sch, "ECO requires a multi-board schematic" );
            auto source = req.source();
            if( source.empty() && editor )
                source = editor->CurrentSource();
            auto model = source.empty() ? MULTIBOARD::MB_SCHEMATIC::Load( path )
                                        : MULTIBOARD::MB_SCHEMATIC::FromSExpr( source );
            model.base_dir = path.parent_path();
            auto actions = selectedActions( req, model );
            if( req.push_to_board() )
            {
                check( !currentHolds().Active() && m_commits.empty(), "Editor is busy" );
                check( !frame() || !frame()->IsContentReadOnly(), "Child board is read-only" );
                verify( model );
                PAD_UPDATES updates;
                for( const auto& action : actions )
                    updates.prepare( board(), model, action );

                auto* commit = static_cast<BOARD_COMMIT*>( getCurrentCommit( ctx.ClientName ) );
                for( auto& [name, net] : updates.nets )
                    commit->Add( net.release() );
                for( auto* fp : updates.footprints )
                    commit->Modify( fp );
                for( auto& [pad, net] : updates.pads )
                    pad->SetNet( net );
                pushCurrentCommit( ctx.ClientName, _( "Multi-board connector ECO" ) );
                onItemsCommitted();
            }
            else
            {
                auto result = MULTIBOARD::ApplyEcoActions( model, actions );
                if( !result.errors.empty() )
                    throw std::invalid_argument( result.errors.front() );
                check( size_t( result.applied_count ) == actions.size(), "Incomplete ECO import" );
            }
            MultiBoardResponse response;
            response.set_source( model.ToSExpr() );
            return response;
        }

        auto out = sch ? processModel<MULTIBOARD::MB_SCHEMATIC>( req, path, editor )
                       : processModel<MULTIBOARD::MB_ASSEMBLY>( req, path, editor );
        if constexpr( open )
        {
            auto* top = dynamic_cast<EDA_BASE_FRAME*>( frame()->Kiway().GetTop() );
            check( top && top->OpenProjectTreeFile( wxString::FromUTF8( path.string() ) )
                           && frame()->Kiway().Player( type, false ),
                   "Open the PCB from the KiCad project manager" );
        }
        return out;
    }
    catch( const Standard_Failure& e )
    {
        ApiResponseStatus status;
        status.set_status( ApiStatusCode::AS_BAD_REQUEST );
        status.set_error_message( e.GetMessageString() ? e.GetMessageString() : "Invalid assembly geometry" );
        return tl::unexpected( status );
    }
    catch( const std::exception& e )
    {
        ApiResponseStatus status;
        status.set_status( ApiStatusCode::AS_BAD_REQUEST );
        status.set_error_message( e.what() );
        return tl::unexpected( status );
    }
}
