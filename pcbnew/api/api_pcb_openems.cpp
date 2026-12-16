// SPDX-License-Identifier: GPL-3.0-or-later
#include <api/api_handler_pcb.h>
#include <api/backplane/openems.pb.h>
#include <board.h>
#include <openems/openems_csxcad_xml.h>
#include <openems/openems_gpu_backend.h>
#include <openems/openems_simulator_frame.h>
#include <pcbnew_settings.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>
#include <filesystem>
#include <thread>
#include <chrono>
#include <pcb_edit_frame.h>

using namespace kiapi::backplane::openems;

void API_HANDLER_PCB::registerOpenEmsHandlers()
{
    registerHandler<ListOpenEmsDevices, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<ListOpenEmsDevices> );
    registerHandler<GetOpenEmsSettings, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<GetOpenEmsSettings> );
    registerHandler<SetOpenEmsSettings, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<SetOpenEmsSettings> );
    registerHandler<OpenOpenEmsFrame, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<OpenOpenEmsFrame> );
    registerHandler<RunOpenEmsSim, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<RunOpenEmsSim> );
    registerHandler<ExportOpenEms, OpenEmsResponse>( &API_HANDLER_PCB::handleOpenEms<ExportOpenEms> );
}

namespace
{
using namespace OPENEMS;
using Devices = std::vector<GPU_DEVICE_INFO>;
constexpr const char* boundaries[] = { "pml_8", "mur", "pec", "pmc" };
constexpr const char* excitations[] = { "gaussian", "sinusoidal", "dirac" };
constexpr const char* densities[] = { "coarse", "medium", "fine", "custom" };

template <size_t N>
int option( const char* const ( &choices )[N], const std::string& value )
{
    for( size_t i = 0; i < N; ++i )
        if( value == choices[i] )
            return i;

    throw std::invalid_argument( "Unknown openEMS option: " + value );
}

void fillPort( Port* out, const PORT_CONFIG& p )
{
    out->set_name( p.name );
    out->set_x_mm( p.xMm );
    out->set_y_mm( p.yMm );
    out->set_width_mm( p.widthMm );
    out->set_length_mm( p.lengthMm );
    out->set_signal_layer( p.signalLayer );
    out->set_reference_layer( p.referenceLayer );
    out->set_z0_ohm( p.impedanceOhm );
    out->set_active( p.active );
    out->set_microstrip( p.type == PORT_TYPE::MICROSTRIP );
    out->set_net( p.netName );
    out->set_source_uuid( p.sourceUuid );
}

void applySettings( PROJECT_SETUP& setup, const Settings& patch, const Devices& devices )
{
    auto& g = setup.solver;
    if( patch.has_backend() )
    {
        option( { "auto", "cpu", "gpu" }, patch.backend() );
        g.backend = int( patch.backend() == "cpu" ? COMPUTE_BACKEND::CPU_MULTI : COMPUTE_BACKEND::GPU_OPENCL );
        g.gpuAutoFallback = patch.backend() == "auto";
    }
    if( patch.has_gpu_index() )
        g.gpuDeviceIndex = patch.gpu_index();
    if( patch.has_gpu_name() )
    {
        auto it = std::find_if( devices.begin(), devices.end(),
                                [&]( const auto& d )
                                {
                                    return d.deviceName == patch.gpu_name();
                                } );
        if( it == devices.end() )
            throw std::invalid_argument( "Unknown OpenCL device" );
        if( !patch.has_gpu_index() )
            g.gpuDeviceIndex = it - devices.begin();
    }
    if( g.gpuDeviceIndex < 0
        || ( ( patch.has_gpu_name() || patch.has_gpu_index() )
             && ( size_t( g.gpuDeviceIndex ) >= devices.size()
                  || ( patch.has_gpu_name() && devices[g.gpuDeviceIndex].deviceName != patch.gpu_name() ) ) ) )
        throw std::invalid_argument( "Invalid OpenCL device selection" );

    if( patch.has_cpu_threads() )
        g.cpuThreads = patch.cpu_threads();
    if( !patch.has_cpu_threads() && g.GetBackend() == COMPUTE_BACKEND::CPU_SINGLE )
        g.cpuThreads = 1;
    if( g.GetBackend() == COMPUTE_BACKEND::CPU_SINGLE || g.GetBackend() == COMPUTE_BACKEND::CPU_MULTI )
        g.backend = int( g.cpuThreads == 1 ? COMPUTE_BACKEND::CPU_SINGLE : COMPUTE_BACKEND::CPU_MULTI );
    if( patch.has_start_ghz() )
        g.fStartGHz = patch.start_ghz();
    if( patch.has_stop_ghz() )
        g.fStopGHz = patch.stop_ghz();
    if( patch.has_points() )
        g.freqPoints = patch.points();
    if( patch.has_cell_mm() )
    {
        g.customCellMm = patch.cell_mm();
        g.meshDensity = int( MESH_DENSITY::CUSTOM );
    }
    if( patch.has_padding_mm() )
        g.airboxPaddingMm = patch.padding_mm();
    if( patch.has_graded_ratio() )
        g.gradedMeshRatio = patch.graded_ratio();
    if( patch.has_max_timesteps() )
        g.maxTimesteps = patch.max_timesteps();
    if( patch.has_end_criteria_db() )
        g.endCriteriaDb = patch.end_criteria_db();
    if( patch.has_boundary() )
        g.boundaryType = option( boundaries, patch.boundary() );
    if( patch.has_excitation() )
        g.excitationType = option( excitations, patch.excitation() );
    if( patch.has_density() )
        g.meshDensity = option( densities, patch.density() );

    for( double v : { g.fStartGHz, g.fStopGHz, g.customCellMm, g.airboxPaddingMm, g.gradedMeshRatio, g.endCriteriaDb } )
        if( !std::isfinite( v ) )
            throw std::invalid_argument( "Non-finite solver setting" );
    std::string error;
    if( !g.Validate( error ) )
        throw std::invalid_argument( error );
    if( g.cpuThreads < 0 || unsigned( g.cpuThreads ) > std::max( 64u, std::thread::hardware_concurrency() ) )
        throw std::invalid_argument( "Invalid CPU thread count" );

    if( patch.auto_ports() && patch.ports_size() )
        throw std::invalid_argument( "Choose automatic or explicit ports" );
    if( patch.auto_ports() || patch.ports_size() )
        setup.ports.clear();
    for( const auto& port : patch.ports() )
    {
        PORT_CONFIG p;
        p.id = setup.ports.size() + 1;
        p.name = port.name().empty() ? "Port " + std::to_string( p.id ) : port.name();
        p.xMm = port.x_mm();
        p.yMm = port.y_mm();
        if( port.has_width_mm() )
            p.widthMm = port.width_mm();
        if( port.has_length_mm() )
            p.lengthMm = port.length_mm();
        if( port.has_z0_ohm() )
            p.impedanceOhm = port.z0_ohm();
        if( port.has_signal_layer() )
            p.signalLayer = PCB_LAYER_ID( port.signal_layer() );
        if( port.has_reference_layer() )
            p.referenceLayer = PCB_LAYER_ID( port.reference_layer() );
        p.active = port.has_active() ? port.active() : p.id == 1;
        if( port.microstrip() )
            p.type = PORT_TYPE::MICROSTRIP;
        p.netName = port.net();
        p.sourceUuid = port.source_uuid();
        setup.ports.push_back( p );
    }
    if( patch.has_auto_ports() && !patch.auto_ports() && setup.ports.empty() )
        throw std::invalid_argument( "Manual mode requires ports" );
    if( setup.ports.size() > 64 )
        throw std::invalid_argument( "Maximum of 64 ports" );
    for( const auto& p : setup.ports )
    {
        if( !( std::abs( p.xMm ) <= 2200 && std::abs( p.yMm ) <= 2200 && p.widthMm > 0 && p.widthMm <= 2200
               && p.lengthMm > 0 && p.lengthMm <= 2200 && p.impedanceOhm > 0 && p.impedanceOhm <= 1e9 )
            || p.signalLayer == p.referenceLayer || !IsCopperLayer( p.signalLayer )
            || !IsCopperLayer( p.referenceLayer ) )
            throw std::invalid_argument( "Invalid port coordinates, dimensions, impedance or copper layers" );
    }
}

void describe( const PROJECT_SETUP& setup, const Devices& devices, OpenEmsResponse& out )
{
    const auto& g = setup.solver;
    auto*       settings = out.mutable_settings();
    const bool  gpu = g.GetBackend() == COMPUTE_BACKEND::GPU_OPENCL;
    const bool  available = size_t( g.gpuDeviceIndex ) < devices.size();
    settings->set_backend( gpu ? ( g.gpuAutoFallback ? "auto" : "gpu" )
                               : ( g.GetBackend() == COMPUTE_BACKEND::EXTERNAL_OPENEMS ? "external" : "cpu" ) );
    settings->set_gpu_index( g.gpuDeviceIndex );
    if( available )
        settings->set_gpu_name( devices[g.gpuDeviceIndex].deviceName );
    settings->set_cpu_threads( g.cpuThreads );
    settings->set_start_ghz( g.fStartGHz );
    settings->set_stop_ghz( g.fStopGHz );
    settings->set_points( g.freqPoints );
    settings->set_cell_mm( g.customCellMm );
    settings->set_padding_mm( g.airboxPaddingMm );
    settings->set_graded_ratio( g.gradedMeshRatio );
    settings->set_max_timesteps( g.maxTimesteps );
    settings->set_end_criteria_db( g.endCriteriaDb );
    settings->set_boundary( boundaries[int( g.GetBoundary() )] );
    settings->set_excitation( excitations[int( g.GetExcitation() )] );
    settings->set_density( densities[int( g.GetMeshDensity() )] );
    settings->set_auto_ports( setup.ports.empty() );
    for( const auto& p : setup.ports )
        fillPort( settings->add_ports(), p );

    auto* cpu = out.add_devices();
    cpu->set_backend( "cpu" );
    cpu->set_name( "CPU" );
    cpu->set_compute_units( std::thread::hardware_concurrency() );
    cpu->set_selected( !gpu || ( !available && g.gpuAutoFallback ) );
    for( size_t i = 0; i < devices.size(); ++i )
    {
        auto* d = out.add_devices();
        d->set_backend( "gpu" );
        d->set_name( devices[i].deviceName );
        d->set_vendor( devices[i].vendorName );
        d->set_compute_units( devices[i].computeUnits );
        d->set_memory_bytes( devices[i].vramBytes );
        d->set_index( i );
        d->set_selected( gpu && i == size_t( g.gpuDeviceIndex ) );
    }
}

void simulate( BOARD* board, const PROJECT_SETUP& setup, bool run, const std::string& xml,
               const std::string& touchstone, OpenEmsResponse& out )
{
    auto           start = std::chrono::steady_clock::now();
    BOARD_EM_MODEL model;
    std::string    error;
    const auto&    g = setup.solver;
    if( !ExtractBoardEmModel( board, setup, g, {}, model, &error ) )
        throw std::runtime_error( error );
    for( const auto& p : model.ports )
        fillPort( out.add_ports(), p );

    const auto n = model.ports.size();
    if( !xml.empty() && std::filesystem::path( xml ).extension() != ".xml" )
        throw std::invalid_argument( "Expected .xml output" );
    if( !touchstone.empty() )
    {
        if( std::filesystem::path( touchstone ).extension() != ".s" + std::to_string( n ) + "p" )
            throw std::invalid_argument( "Touchstone extension must match the port count" );
        for( const auto& p : model.ports )
            if( p.impedanceOhm != model.ports.front().impedanceOhm )
                throw std::invalid_argument( "Touchstone 1.x requires a common reference impedance" );
    }
    if( run || !touchstone.empty() )
    {
        if( !n || n > 64 || n * n * g.freqPoints > 1000000 || n * g.maxTimesteps > 8000000 )
            throw std::invalid_argument( "Missing ports or excessive port/sweep dimensions" );
        if( g.GetBackend() == COMPUTE_BACKEND::EXTERNAL_OPENEMS )
            throw std::invalid_argument( "Select a native backend (auto, cpu or gpu)" );
        if( model.mesh.TotalCells() > 16000000 )
            throw std::invalid_argument( "FDTD grid too large. Select a coarser mesh." );
        const auto result = RunFdtdSimulation( model, g );
        if( !result.success )
            throw std::runtime_error( result.errorMessage );
        out.set_backend( result.executedBackend == COMPUTE_BACKEND::GPU_OPENCL ? "gpu" : "cpu" );
        out.set_device_name( result.executedDeviceName );
        out.set_fallback( result.usedFallback );
        out.set_cell_count( result.totalCells );
        out.set_timesteps( result.stepsExecuted );
        out.set_elapsed_ms( result.elapsedMs );
        out.set_wall_ms(
                std::chrono::duration<double, std::milli>( std::chrono::steady_clock::now() - start ).count() );
        out.set_dt_seconds( result.dtSec );
        out.set_final_energy_db( result.finalEnergyDb );
        if( !result.fieldSliceXY.empty() )
            out.set_field_drive_port( 0 );
        out.set_msamples_per_sec( result.mSamplesPerSec );
        out.set_nx( result.nx );
        out.set_ny( result.ny );
        out.set_nz( result.nz );
        out.set_field_z_mm( result.fieldSliceZMm );
        out.set_field_samples( result.fieldSliceXY.size() );
        out.set_threads_used( result.threadsUsed );
        for( size_t f = 0; f < result.freqsGHz.size(); ++f )
        {
            out.add_frequency_ghz( result.freqsGHz[f] );
            const auto& matrix = result.sMatrix.at( f );
            for( auto value : matrix )
            {
                if( !std::isfinite( std::abs( value ) ) )
                    throw std::runtime_error( "Non-finite FDTD output" );
                auto* sample = out.add_s();
                sample->set_real( value.real() );
                sample->set_imag( value.imag() );
                sample->set_db( 20 * std::log10( std::max( 1e-15, std::abs( value ) ) ) );
                sample->set_phase_deg( std::arg( value ) * 180.0 / M_PI );
            }
            for( size_t p = 0; p < n; ++p )
            {
                const auto reflection = matrix.at( p * n + p );
                auto*      zin = out.add_zin();
                if( std::abs( 1.0 - reflection ) < 1e-12 )
                    zin->set_singular( true );
                else
                {
                    auto z = model.ports[p].impedanceOhm * ( 1.0 + reflection ) / ( 1.0 - reflection );
                    zin->set_real_ohm( z.real() );
                    zin->set_imag_ohm( z.imag() );
                }
            }
        }
        if( !touchstone.empty()
            && !WriteTouchstoneFile( touchstone, result.freqsGHz, result.sMatrix, result.numPorts, result.z0Ohm, true,
                                     &error ) )
            throw std::runtime_error( error );
        out.set_touchstone_path( touchstone );
    }
    if( !xml.empty() && !WriteCsxCadXmlFile( xml, model, g, &error ) )
        throw std::runtime_error( error );
    out.set_xml_path( xml );
}
} // namespace

template <typename T>
HANDLER_RESULT<OpenEmsResponse> API_HANDLER_PCB::handleOpenEms( const HANDLER_CONTEXT<T>& ctx )
{
    using namespace OPENEMS;
    const auto& req = ctx.Request;
    if( auto busy = checkForBusy() )
        return tl::unexpected( *busy );
    if( auto valid = validateDocument( req.board() ); !valid )
        return tl::unexpected( valid.error() );

    try
    {
        constexpr bool open = std::is_same_v<T, OpenOpenEmsFrame>;
        if constexpr( open )
            if( auto err = checkForHeadless( "OpenOpenEmsFrame" ) )
                return tl::unexpected( *err );

        auto* window = frame() ? static_cast<OPENEMS_SIMULATOR_FRAME*>(
                                         frame()->Kiway().Player( FRAME_PCB_EM_SIMULATOR, open ) )
                               : nullptr;
        if constexpr( open )
        {
            if( !window )
                throw std::runtime_error( "Cannot create EM simulator" );
            if( !window->IsSimulationRunning() )
                window->SyncFromBoard( false );
            window->Show();
            window->Raise();
        }
        PROJECT_SETUP setup;
        std::string   error;
        auto          path = PROJECT_SETUP::SidecarPathForBoard( board()->GetFileName().ToStdString() );
        if( window )
            setup = window->ProjectSetup();
        else if( !path.empty() && std::filesystem::exists( path ) && !setup.LoadFromFile( path, &error ) )
            throw std::runtime_error( error );
        if( setup.useGlobalSolverSettings )
            if( auto* cfg = Pgm().GetSettingsManager().GetAppSettings<PCBNEW_SETTINGS>( "pcbnew" ) )
                setup.solver = cfg->m_OpenEms;
        const auto      devices = EnumerateGpuDevices();
        OpenEmsResponse out;
        if constexpr( std::is_same_v<T, SetOpenEmsSettings> )
        {
            if( !req.has_settings() || path.empty() || ( window && window->IsSimulationRunning() ) )
                throw std::invalid_argument( "Settings require a saved board and an idle simulator" );
            applySettings( setup, req.settings(), devices );
            setup.useGlobalSolverSettings = false;
            if( currentHolds().exclusive || !m_activeClients.empty() )
                throw std::invalid_argument( "Cannot change settings while the editor is busy" );
            if( !setup.SaveToFile( path, &error ) )
                throw std::runtime_error( error );
            if( window )
                window->ApplyProjectSetup( setup );
        }
        if constexpr( std::is_same_v<T, RunOpenEmsSim> || std::is_same_v<T, ExportOpenEms> )
        {
            constexpr bool run = std::is_same_v<T, RunOpenEmsSim>;
            if( !run && req.xml_path().empty() && req.touchstone_path().empty() )
                throw std::invalid_argument( "Specify an XML or Touchstone path" );
            applySettings( setup, req.overrides(), devices );
            simulate( board(), setup, run, req.xml_path(), req.touchstone_path(), out );
        }
        describe( setup, devices, out );
        return out;
    }
    catch( const std::exception& e )
    {
        ApiResponseStatus status;
        status.set_status( ApiStatusCode::AS_BAD_REQUEST );
        status.set_error_message( e.what() );
        return tl::unexpected( status );
    }
}
