// SPDX-License-Identifier: GPL-3.0-or-later
// Exercise the native OpenGL scene builder on a dedicated Xvfb display.
#include <kicad_gl/kiglad.h>
#include <wx/app.h>
#include <wx/frame.h>
#include <wx/glcanvas.h>
#include <wx/filename.h>
#include <fstream>
#include <kicad_gl/gl_context_mgr.h>
#include <mock_pgm_base.h>
#include <pgm_base.h>
#include <settings/settings_manager.h>
#include <settings/kicad_settings.h>
#include <pcbnew_settings.h>
#include <board.h>
#include <pcb_io/pcb_io_mgr.h>
#include <3d_rendering/opengl/render_3d_opengl.h>
#include <3d_rendering/track_ball.h>
#include <project_pcb.h>
#include "timing.h"

static bool render( BOARD& aBoard, wxGLCanvas* aCanvas )
{
    auto* manager = Pgm().GetGLContextManager();
    wxGLContext* ctx = manager->CreateCtx( aCanvas );

    if( !ctx || !manager->LockCtx( ctx, aCanvas ) || !gladLoaderLoadGL() )
        return false;

    std::cout << "Renderer " << glGetString( GL_RENDERER ) << std::endl;
    wxSize size = aCanvas->GetClientSize();
    std::vector<unsigned char> pixels( size.x * size.y * 4 );

    {
        auto& cfg = *Pgm().GetSettingsManager().GetAppSettings<EDA_3D_VIEWER_SETTINGS>( "3d_viewer" );
        BOARD_ADAPTER adapter;
        adapter.SetBoard( &aBoard );
        adapter.m_Cfg = &cfg;
        adapter.m_IsBoardView = false;
        cfg.m_Render.engine = RENDER_ENGINE::OPENGL;
        adapter.SetVisibleLayers( adapter.GetVisibleLayers() );
        std::cout << "Visible layers " << adapter.GetVisibleLayers().count() << std::endl;
        adapter.Set3dCacheManager( PROJECT_PCB::Get3DCacheManager( aBoard.GetProject() ) );
        TRACK_BALL camera( 2 * RANGE_SCALE_3D );
        camera.SetProjection( PROJECTION_TYPE::ORTHO );
        camera.SetCurWindowSize( size );
        RENDER_3D_OPENGL renderer( nullptr, adapter, camera );
        renderer.SetCurWindowSize( size );
        measure( [&]()
        {
            renderer.ReloadRequest();
            renderer.Redraw( false );
            manager->RunWithoutCtxLock( [&]() { renderer.JoinBgWorker(); } );
            camera.ViewCommand_T1( VIEW3D_TYPE::VIEW3D_TOP );
            camera.Interpolate( 1.0f );
            camera.SetT0_and_T1_current_T();
            renderer.Redraw( false );
            glFinish();
        } );

        glReadPixels( 0, 0, size.x, size.y, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data() );

        if( glGetError() != GL_NO_ERROR )
            return false;
    }

    manager->UnlockCtx( ctx );
    manager->DestroyCtx( ctx );
    std::ofstream output( std::getenv( "KPERF_OUTPUT" ), std::ios::binary );
    output.write( reinterpret_cast<char*>( pixels.data() ), pixels.size() );
    return output.good();
}

int main( int argc, char** argv )
{
    if( !std::getenv( "KPERF_VIRTUAL_DISPLAY" ) )
        return 2;

    wxApp::SetInstance( new wxApp );

    if( !wxEntryStart( argc, argv ) )
        return 3;

    delete wxLog::SetActiveTarget( new wxLogStderr );
    SetPgm( new MOCK_PGM_BASE() );
    Pgm().InitPgm( true, true );
    auto& settings = Pgm().GetSettingsManager();
    settings.RegisterSettings( new PCBNEW_SETTINGS, false );
    settings.RegisterSettings( new KICAD_SETTINGS, false );
    settings.RegisterSettings( new EDA_3D_VIEWER_SETTINGS, false );
    settings.Load();
    wxString path = wxString::FromUTF8( std::getenv( "KPERF_INPUT" ) );
    wxFileName project( path );
    project.SetExt( "kicad_pro" );

    if( !settings.LoadProject( project.GetFullPath() ) )
        return 4;

    auto board = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP, path, {}, nullptr, nullptr );
    board->SetProject( &settings.Prj() );
    auto* frame = new wxFrame( nullptr, wxID_ANY, "KiCad GL QA" );
    int attrs[] = { WX_GL_RGBA, WX_GL_DOUBLEBUFFER, WX_GL_DEPTH_SIZE, 24, WX_GL_STENCIL_SIZE, 8, 0 };
    auto* canvas = new wxGLCanvas( frame, wxID_ANY, attrs );
    frame->SetClientSize( 1600, 900 );
    frame->Show();
    wxYield();
    bool ok = render( *board, canvas );
    delete frame;
    board.reset();
    Pgm().Destroy();
    wxEntryCleanup();
    return ok ? 0 : 5;
}
