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
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/gpl-3.0.html
 */

#include "multiboard_reports.h"
#include "multiboard_board.h"
#include "multiboard_render.h"

#include <cli/exit_codes.h>
#include <jobs/job_multiboard.h>
#include <json_common.h>
#include <reporter.h>

#include <STEPControl_Reader.hxx>
#include <TopExp_Explorer.hxx>

#include <wx/image.h>
#include <wx/filename.h>

#include <algorithm>
#include <fstream>
#include <optional>
#include <set>
#include <sstream>


namespace
{
std::string q( const std::string& aText )
{
    std::string out = "\"";

    for( char c : aText )
    {
        if( c == '"' || c == '\\' )
            out += '\\';

        out += c;
    }

    return out + "\"";
}


std::string csv( const std::string& aText )
{
    if( aText.find_first_of( ",\"\n" ) == std::string::npos )
        return aText;

    std::string out = "\"";

    for( char c : aText )
    {
        if( c == '"' )
            out += '"';

        out += c;
    }

    return out + "\"";
}


std::string interferenceKind( MB_INTERFERENCE_KIND aKind )
{
    switch( aKind )
    {
    case MB_INTERFERENCE_KIND::COLLISION:       return "collision";
    case MB_INTERFERENCE_KIND::BOARD_CLEARANCE: return "board_clearance";
    case MB_INTERFERENCE_KIND::MATED:           return "mated";
    }

    return "";
}


bool writeOrReport( const wxString& aOutput, const std::string& aText, REPORTER& aReporter )
{
    if( aOutput.IsEmpty() )
    {
        aReporter.Report( wxString::FromUTF8( aText ), RPT_SEVERITY_INFO );
        return true;
    }

    std::ofstream out( aOutput.ToStdString(), std::ios::binary | std::ios::trunc );

    if( !out )
    {
        aReporter.Report( wxString::Format( _( "Cannot write %s" ), aOutput ), RPT_SEVERITY_ERROR );
        return false;
    }

    out << aText;
    return true;
}
} // namespace


std::string MbFormatNetlist( const MB_SYSTEM& aSystem )
{
    std::ostringstream o;
    o << "(multiboard_netlist\n";
    o << "\t(version " << MULTIBOARD_FILE_VERSION << ")\n";
    o << "\t(design " << q( aSystem.name ) << ")\n";

    for( const MB_MODULE& m : aSystem.modules )
        o << "\t(board " << q( m.name ) << " (project " << q( m.project ) << "))\n";

    for( const MB_SYSTEM_NET& net : MbPropagateNets( aSystem ) )
    {
        o << "\t(net (name " << q( net.name ) << ")\n";

        for( const auto& [module, child] : net.board_nets )
        {
            if( !child.empty() && child[0] != '?' )
                o << "\t\t(board_net (board " << q( module ) << ") (net " << q( child ) << "))\n";
        }

        for( const std::string& pin : net.pins )
        {
            // MODULE.REF.PIN
            const size_t a = pin.find( '.' );
            const size_t b = pin.find( '.', a + 1 );
            o << "\t\t(node (board " << q( pin.substr( 0, a ) ) << ") (ref "
              << q( pin.substr( a + 1, b - a - 1 ) ) << ") (pin " << q( pin.substr( b + 1 ) )
              << "))\n";
        }

        o << "\t)\n";
    }

    o << ")\n";
    return o.str();
}


std::string MbFormatBomCsv( const MB_SYSTEM& aSystem )
{
    std::ostringstream o;
    o << "Item,Kind,Board,Reference,Footprint,Value,Pins,Connection,Length (mm)\n";

    int                                   item = 1;
    std::set<std::pair<std::string, std::string>> listed;

    for( const MB_CONNECTION& c : aSystem.connections )
    {
        const std::string label = c.from_module + " " + c.from_entry + " -> " + c.to_module + " "
                                  + c.to_entry;

        for( const auto& [module, ref] : { std::pair{ c.from_module, c.from_entry },
                                           std::pair{ c.to_module, c.to_entry } } )
        {
            const MB_ENTRY* e = aSystem.FindEntry( module, ref );

            if( !e || !listed.insert( { module, ref } ).second )
                continue;

            o << item++ << ",Connector," << csv( module ) << "," << csv( ref ) << ","
              << csv( e->footprint ) << "," << csv( e->value ) << "," << e->PinCount() << ","
              << csv( label ) << ",\n";
        }

        if( c.type != MB_CONNECTION_TYPE::DIRECT )
        {
            const MB_ENTRY* from = aSystem.FindEntry( c.from_module, c.from_entry );
            char            length[32] = "";

            if( c.length_mm > 0 )
                snprintf( length, sizeof( length ), "%.1f", c.length_mm );

            o << item++ << "," << MbConnectionTypeLabel( c.type ) << ",,,"
              << csv( c.harness.empty() ? MbConnectionTypeLabel( c.type ) + " assembly" : c.harness )
              << ",," << c.EffectivePins( from ).size() << "," << csv( label ) << "," << length
              << "\n";
        }
    }

    return o.str();
}


std::string MbFormatConnectionsCsv( const MB_SYSTEM& aSystem )
{
    std::ostringstream o;
    o << "Type,From Board,From Connector,From Pin,From Net,To Board,To Connector,To Pin,To Net,"
         "System Net,Status\n";

    for( const MB_LINK_ROW& r : MbConnectionRows( aSystem ) )
    {
        o << MbConnectionTypeLabel( r.type ) << "," << csv( r.from_module ) << ","
          << csv( r.from_entry ) << "," << csv( r.from_pin ) << "," << csv( r.from_net ) << ","
          << csv( r.to_module ) << "," << csv( r.to_entry ) << "," << csv( r.to_pin ) << ","
          << csv( r.to_net ) << "," << csv( r.system_net ) << "," << MbLinkStatusLabel( r.status )
          << "\n";
    }

    return o.str();
}


std::string MbInterferenceText( const MB_INTERFERENCE& aHit )
{
    char buf[512];

    switch( aHit.kind )
    {
    case MB_INTERFERENCE_KIND::COLLISION:
        snprintf( buf, sizeof( buf ), "3D collision: %s %s overlaps %s %s (%.2f mm^3 at %.1f, %.1f, %.1f mm)",
                  aHit.board_a.c_str(), aHit.part_a.c_str(), aHit.board_b.c_str(),
                  aHit.part_b.c_str(), aHit.volume_mm3, aHit.location[0], aHit.location[1],
                  aHit.location[2] );
        break;

    case MB_INTERFERENCE_KIND::BOARD_CLEARANCE:
        snprintf( buf, sizeof( buf ), "Board clearance: %s and %s are %.2f mm apart",
                  aHit.board_a.c_str(), aHit.board_b.c_str(), aHit.distance_mm );
        break;

    case MB_INTERFERENCE_KIND::MATED:
        snprintf( buf, sizeof( buf ), "Mated: %s %s engages %s %s (%.2f mm^3 pin engagement)",
                  aHit.board_a.c_str(), aHit.part_a.c_str(), aHit.board_b.c_str(),
                  aHit.part_b.c_str(), aHit.volume_mm3 );
        break;
    }

    return buf;
}


std::string MbFormatErcReport( const MB_SYSTEM& aSystem, const std::vector<MB_ERC_ITEM>& aItems,
                               const std::vector<MB_INTERFERENCE>* aInterference )
{
    std::ostringstream o;
    int                errors = 0, warnings = 0;

    o << "** Multi-board ERC report for " << aSystem.name << " **\n";
    o << "** " << aSystem.modules.size() << " board modules, " << aSystem.connections.size()
      << " connections **\n\n";

    for( const MB_ERC_ITEM& item : aItems )
    {
        const bool error = item.severity == MB_SEVERITY::ERROR;
        ( error ? errors : warnings )++;
        o << "[" << MbErcCodeToken( item.code ) << "]: " << MbErcCodeTitle( item.code ) << "\n";
        o << "    ; " << ( error ? "error" : "warning" ) << "\n";
        o << "    " << item.message << "\n";
    }

    if( aInterference )
    {
        o << "\n** 3D assembly **\n";

        for( const MB_INTERFERENCE& hit : *aInterference )
        {
            if( hit.kind == MB_INTERFERENCE_KIND::COLLISION )
                errors++;
            else if( hit.kind == MB_INTERFERENCE_KIND::BOARD_CLEARANCE )
                warnings++;

            o << "[" << interferenceKind( hit.kind ) << "]: " << MbInterferenceText( hit ) << "\n";
        }
    }

    o << "\n** Found " << errors << " errors and " << warnings << " warnings **\n";
    return o.str();
}


std::string MbFormatErcJson( const MB_SYSTEM& aSystem, const std::vector<MB_ERC_ITEM>& aItems,
                             const std::vector<MB_INTERFERENCE>* aInterference )
{
    nlohmann::json j;
    j["design"] = aSystem.name;
    j["boards"] = nlohmann::json::array();

    for( const MB_MODULE& m : aSystem.modules )
        j["boards"].push_back( { { "name", m.name }, { "project", m.project },
                                 { "entries", m.entries.size() } } );

    j["violations"] = nlohmann::json::array();

    for( const MB_ERC_ITEM& item : aItems )
    {
        j["violations"].push_back( { { "type", MbErcCodeToken( item.code ) },
                                     { "title", MbErcCodeTitle( item.code ) },
                                     { "severity", item.severity == MB_SEVERITY::ERROR ? "error"
                                                                                       : "warning" },
                                     { "description", item.message },
                                     { "connection", item.connection },
                                     { "board", item.module },
                                     { "connector", item.entry },
                                     { "pin", item.pin } } );
    }

    if( aInterference )
    {
        j["interference"] = nlohmann::json::array();

        for( const MB_INTERFERENCE& hit : *aInterference )
        {
            j["interference"].push_back( { { "type", interferenceKind( hit.kind ) },
                                           { "board_a", hit.board_a }, { "part_a", hit.part_a },
                                           { "board_b", hit.board_b }, { "part_b", hit.part_b },
                                           { "volume_mm3", hit.volume_mm3 },
                                           { "distance_mm", hit.distance_mm },
                                           { "location_mm", hit.location } } );
        }
    }

    return j.dump( 2 ) + "\n";
}


namespace
{
struct LOADED
{
    MB_SYSTEM                  system;
    std::optional<MB_ASSEMBLY> assembly;
    std::filesystem::path      systemPath;
    std::filesystem::path      assemblyPath;
};


LOADED loadDesign( const wxString& aFile )
{
    LOADED      result;
    wxFileName  fn( aFile );
    fn.MakeAbsolute();

    if( fn.GetExt() == wxT( "kicad_mbasm" ) )
    {
        result.assemblyPath = fn.GetFullPath().ToStdString();
        result.assembly = MB_ASSEMBLY::Load( result.assemblyPath );
        result.systemPath = result.assembly->SystemPath();
    }
    else
    {
        result.systemPath = fn.GetFullPath().ToStdString();
        wxFileName asmFn( fn );
        asmFn.SetExt( wxT( "kicad_mbasm" ) );

        if( asmFn.FileExists() )
        {
            result.assemblyPath = asmFn.GetFullPath().ToStdString();
            result.assembly = MB_ASSEMBLY::Load( result.assemblyPath );
        }
    }

    result.system = MB_SYSTEM::Load( result.systemPath );
    return result;
}


std::vector<MB_RENDER_ITEM> renderItems( const MB_RESOLVED_ASSEMBLY& aResolved,
                                         MB_GEOMETRY_CACHE& aCache,
                                         const std::set<std::pair<std::string, std::string>>& aHot )
{
    std::vector<MB_RENDER_ITEM> items;

    for( const MB_RESOLVED_BOARD& board : aResolved.boards )
    {
        if( !board.visible )
            continue;

        const MB_BOARD_GEOMETRY& g = aCache.Get( board.module, board.pcb );

        for( const MB_PART& part : g.parts )
        {
            MB_RENDER_ITEM item;
            item.part = &part;
            item.transform = board.transform;

            if( aHot.count( { board.module, part.name } ) )
            {
                item.tint = { 235, 60, 50 };
                item.tint_amount = 0.55f;
            }

            items.push_back( item );
        }
    }

    return items;
}
} // namespace


int MbRunJob( JOB_MULTIBOARD& aJob, REPORTER& aReporter )
{
    using namespace CLI;
    LOADED design;

    try
    {
        design = loadDesign( aJob.filename );
    }
    catch( const std::exception& e )
    {
        aReporter.Report( wxString::FromUTF8( e.what() ), RPT_SEVERITY_ERROR );
        return EXIT_CODES::ERR_INVALID_INPUT_FILE;
    }

    MB_SYSTEM& sys = design.system;

    try
    {
        switch( aJob.action )
        {
        case JOB_MULTIBOARD::ACTION::NETLIST:
            return writeOrReport( aJob.output, MbFormatNetlist( sys ), aReporter )
                           ? EXIT_CODES::OK : EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;

        case JOB_MULTIBOARD::ACTION::BOM:
            return writeOrReport( aJob.output, MbFormatBomCsv( sys ), aReporter )
                           ? EXIT_CODES::OK : EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;

        case JOB_MULTIBOARD::ACTION::ERC:
        {
            const MB_LIVE            live = MbLoadLive( sys );
            std::vector<MB_ERC_ITEM> items = MbRunErc( sys, &live );
            std::vector<MB_INTERFERENCE> hits;
            bool                         haveHits = false;

            if( design.assembly )
            {
                MB_GEOMETRY_CACHE    cache;
                MB_RESOLVED_ASSEMBLY resolved = MbResolveAssembly( *design.assembly, sys, live );

                for( const std::string& err : resolved.errors )
                    aReporter.Report( wxString::FromUTF8( err ), RPT_SEVERITY_ERROR );

                for( MB_ERC_ITEM& item : MbCheckMatePins( resolved, *design.assembly, sys, live ) )
                    items.push_back( std::move( item ) );

                hits = MbCheckInterference( resolved, *design.assembly,
                                            [&]( const MB_RESOLVED_BOARD& b ) -> const MB_BOARD_GEOMETRY&
                                            { return cache.Get( b.module, b.pcb ); } );
                haveHits = true;
            }

            const std::string text = aJob.format == wxT( "json" )
                                             ? MbFormatErcJson( sys, items, haveHits ? &hits : nullptr )
                                             : MbFormatErcReport( sys, items, haveHits ? &hits : nullptr );

            if( !writeOrReport( aJob.output, text, aReporter ) )
                return EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;

            const bool errors = std::any_of( items.begin(), items.end(),
                                             []( const MB_ERC_ITEM& i ) { return i.severity == MB_SEVERITY::ERROR; } )
                                || std::any_of( hits.begin(), hits.end(),
                                                []( const MB_INTERFERENCE& h ) { return h.kind == MB_INTERFERENCE_KIND::COLLISION; } );

            return aJob.exitCodeViolations && errors ? EXIT_CODES::ERR_RC_VIOLATIONS : EXIT_CODES::OK;
        }

        case JOB_MULTIBOARD::ACTION::ECO:
        {
            const MB_LIVE live = MbLoadLive( sys );
            std::vector<MB_ECO_ACTION> actions = aJob.ecoUpdateChildren ? MbPlanUpdateChildren( sys )
                                                                         : MbPlanImport( sys, live );
            std::ostringstream o;
            o << ( aJob.ecoUpdateChildren ? "Update Child Boards" : "Import Changes" ) << ": "
              << actions.size() << " action(s)\n";

            for( const MB_ECO_ACTION& a : actions )
                o << "  [x] " << a.Describe() << "\n";

            aReporter.Report( wxString::FromUTF8( o.str() ), RPT_SEVERITY_INFO );

            if( !aJob.apply || actions.empty() )
                return EXIT_CODES::OK;

            const int applied = aJob.ecoUpdateChildren
                                        ? MbApplyUpdateChildren( sys, actions, &aReporter )
                                        : MbApplyImport( sys, live, actions );
            sys.Save( design.systemPath );
            aReporter.Report( wxString::Format( _( "Applied %d action(s); saved %s" ), applied,
                                                wxString::FromUTF8( design.systemPath.string() ) ),
                              RPT_SEVERITY_INFO );
            return EXIT_CODES::OK;
        }

        case JOB_MULTIBOARD::ACTION::STEP:
        case JOB_MULTIBOARD::ACTION::RENDER:
        {
            if( !design.assembly )
            {
                aReporter.Report( _( "No .kicad_mbasm assembly found for this design" ),
                                  RPT_SEVERITY_ERROR );
                return EXIT_CODES::ERR_INVALID_INPUT_FILE;
            }

            const MB_LIVE        live = MbLoadLive( sys );
            MB_RESOLVED_ASSEMBLY resolved = MbResolveAssembly( *design.assembly, sys, live );
            MB_GEOMETRY_CACHE    cache;

            for( const std::string& err : resolved.errors )
                aReporter.Report( wxString::FromUTF8( err ), RPT_SEVERITY_ERROR );

            if( !resolved.errors.empty() )
                return EXIT_CODES::ERR_INVALID_INPUT_FILE;

            if( aJob.action == JOB_MULTIBOARD::ACTION::STEP )
            {
                if( !MbExportAssemblyStep( resolved, sys.name, aJob.output.ToStdString(), cache,
                                           &NULL_REPORTER::GetInstance() ) )
                {
                    aReporter.Report( _( "Assembly STEP export failed" ), RPT_SEVERITY_ERROR );
                    return EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;
                }

                // Verify what was written: read it back and count the solids.
                STEPControl_Reader reader;
                int                solids = 0;

                if( reader.ReadFile( aJob.output.ToStdString().c_str() ) == IFSelect_RetDone
                    && reader.TransferRoots() > 0 )
                {
                    for( TopExp_Explorer ex( reader.OneShape(), TopAbs_SOLID ); ex.More(); ex.Next() )
                        solids++;
                }

                aReporter.Report( wxString::Format( _( "Wrote %s: %d boards, %d solids" ),
                                                    aJob.output, (int) resolved.boards.size(), solids ),
                                  RPT_SEVERITY_INFO );
                return solids > 0 ? EXIT_CODES::OK : EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;
            }

            std::vector<MB_INTERFERENCE> hits = MbCheckInterference(
                    resolved, *design.assembly,
                    [&]( const MB_RESOLVED_BOARD& b ) -> const MB_BOARD_GEOMETRY&
                    { return cache.Get( b.module, b.pcb ); } );

            std::set<std::pair<std::string, std::string>> hot;
            std::vector<MB_RENDER_OVERLAY>               overlays;

            for( const MB_INTERFERENCE& hit : hits )
            {
                if( hit.kind != MB_INTERFERENCE_KIND::COLLISION )
                    continue;

                hot.insert( { hit.board_a, hit.part_a } );
                hot.insert( { hit.board_b, hit.part_b } );
                overlays.push_back( MbOverlayFromShape( hit.overlap, { 255, 20, 20 } ) );
                aReporter.Report( wxString::FromUTF8( MbInterferenceText( hit ) ), RPT_SEVERITY_WARNING );
            }

            std::vector<MB_RENDER_ITEM> items = renderItems( resolved, cache, hot );
            std::array<double, 3>       lo, hi;
            MB_CAMERA                   camera;
            camera.yaw_deg = aJob.yaw;
            camera.pitch_deg = aJob.pitch;

            if( MbItemsBounds( items, lo, hi ) )
                camera.Fit( lo, hi );

            MB_RENDERER          renderer;
            std::vector<uint8_t> rgb = renderer.Render( aJob.width, aJob.height, items, overlays,
                                                        camera, 2 );

            if( !wxImage::FindHandler( wxBITMAP_TYPE_PNG ) )
                wxImage::AddHandler( new wxPNGHandler );

            wxImage image( aJob.width, aJob.height, false );
            std::copy( rgb.begin(), rgb.end(), image.GetData() );

            if( !image.SaveFile( aJob.output, wxBITMAP_TYPE_PNG ) )
                return EXIT_CODES::ERR_INVALID_OUTPUT_CONFLICT;

            size_t triangles = 0;

            for( const MB_RENDER_ITEM& item : items )
                triangles += item.part->colors.size();

            aReporter.Report( wxString::Format( _( "Rendered %s (%zu parts, %zu triangles)" ),
                                                aJob.output, items.size(), triangles ),
                              RPT_SEVERITY_INFO );
            return EXIT_CODES::OK;
        }
        }
    }
    catch( const std::exception& e )
    {
        aReporter.Report( wxString::FromUTF8( e.what() ), RPT_SEVERITY_ERROR );
        return EXIT_CODES::ERR_INVALID_INPUT_FILE;
    }

    return EXIT_CODES::ERR_UNKNOWN;
}
