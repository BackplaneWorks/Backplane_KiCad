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

#include "multiboard_board.h"

#include <base_units.h>
#include <board.h>
#include <board_design_settings.h>
#include <footprint.h>
#include <netinfo.h>
#include <pad.h>
#include <pcb_field.h>
#include <pcb_io/pcb_io_mgr.h>
#include <pgm_base.h>
#include <project.h>
#include <reporter.h>
#include <lockfile.h>
#include <deque>
#include <tuple>
#include <settings/settings_manager.h>
#include <wx/filename.h>

#include <wx/string.h>

#include <algorithm>
#include <map>
#include <set>


namespace
{
std::string utf8( const wxString& aText )
{
    return std::string( aText.ToUTF8() );
}


bool referencePrefixIsConnector( const wxString& aRef )
{
    wxString prefix;

    for( wxUniChar c : aRef )
    {
        if( wxIsalpha( c ) )
            prefix += c;
        else
            break;
    }

    prefix.MakeUpper();
    return prefix == wxT( "J" ) || prefix == wxT( "P" ) || prefix == wxT( "CN" )
           || prefix == wxT( "X" ) || prefix == wxT( "CON" ) || prefix == wxT( "XS" );
}


wxString boolField( const FOOTPRINT& aFootprint, const wxString& aName )
{
    if( PCB_FIELD* field = aFootprint.GetField( aName ) )
        return field->GetText().Lower().Trim().Trim( false );

    return wxEmptyString;
}
} // namespace


bool MbIsBoardEntry( const FOOTPRINT& aFootprint )
{
    const wxString explicitFlag = boolField( aFootprint, wxT( "Board Entry" ) );

    if( explicitFlag == wxT( "yes" ) || explicitFlag == wxT( "true" ) || explicitFlag == wxT( "1" ) )
        return true;

    if( explicitFlag == wxT( "no" ) || explicitFlag == wxT( "false" ) || explicitFlag == wxT( "0" ) )
        return false;

    std::set<wxString> numbers;

    for( const PAD* pad : aFootprint.Pads() )
    {
        if( !pad->GetNumber().IsEmpty() )
            numbers.insert( pad->GetNumber() );
    }

    if( numbers.size() < 2 )
        return false;

    const wxString lib = wxString( aFootprint.GetFPID().GetLibNickname().wx_str() ).Lower();

    return referencePrefixIsConnector( aFootprint.GetReference() )
           || lib.StartsWith( wxT( "connector" ) );
}


MB_ENTRY MbEntryFromFootprint( const FOOTPRINT& aFootprint )
{
    MB_ENTRY entry;
    entry.ref = utf8( aFootprint.GetReference() );
    entry.footprint = utf8( aFootprint.GetFPIDAsString() );
    entry.value = utf8( aFootprint.GetValue() );
    entry.bottom = aFootprint.IsFlipped();
    entry.x_mm = pcbIUScale.IUTomm( aFootprint.GetPosition().x );
    entry.y_mm = pcbIUScale.IUTomm( aFootprint.GetPosition().y );
    entry.rotation_deg = aFootprint.GetOrientationDegrees();

    std::map<std::string, MB_PIN, decltype( &MbPinLess )> pins( &MbPinLess );

    for( const PAD* pad : aFootprint.Pads() )
    {
        const std::string number = utf8( pad->GetNumber() );

        if( number.empty() )
            continue;   // mechanical pads are not pins

        // Several pads may share a number (shield tabs); the first one with a net wins.
        auto it = pins.find( number );

        if( it == pins.end() || it->second.net.empty() )
        {
            MB_PIN pin{ number, utf8( pad->GetNetname() ) };
            pin.at = std::array<double, 2>{ pcbIUScale.IUTomm( pad->GetPosition().x ),
                                            pcbIUScale.IUTomm( pad->GetPosition().y ) };
            pins[number] = pin;
        }
    }

    for( const auto& [number, pin] : pins )
        entry.pins.push_back( pin );

    return entry;
}


std::vector<MB_ENTRY> MbDiscoverEntries( const BOARD& aBoard )
{
    std::vector<MB_ENTRY> entries;

    for( const FOOTPRINT* fp : aBoard.Footprints() )
    {
        if( MbIsBoardEntry( *fp ) )
            entries.push_back( MbEntryFromFootprint( *fp ) );
    }

    std::sort( entries.begin(), entries.end(),
               []( const MB_ENTRY& a, const MB_ENTRY& b ) { return MbPinLess( a.ref, b.ref ); } );
    return entries;
}


std::shared_ptr<BOARD> MbLoadChildBoard( const std::filesystem::path& aPcb )
{
    if( !std::filesystem::exists( aPcb ) )
        throw std::runtime_error( "child board not found: " + aPcb.string() );

    SETTINGS_MANAGER& mgr = Pgm().GetSettingsManager();
    const wxString    proPath = wxString::FromUTF8(
            std::filesystem::path( aPcb ).replace_extension( ".kicad_pro" ).string() );
    PROJECT*          project = nullptr;
    bool              ownsProject = false;

    if( wxFileName::FileExists( proPath ) )
    {
        project = mgr.GetProject( proPath );

        if( !project && mgr.LoadProject( proPath, false ) )
        {
            project = mgr.GetProject( proPath );
            ownsProject = project != nullptr;
        }
    }

    std::unique_ptr<BOARD> board;

    try
    {
        board = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP, wxString::FromUTF8( aPcb.string() ),
                                  nullptr, project );
    }
    catch( const IO_ERROR& e )
    {
        if( ownsProject )
            mgr.UnloadProject( project, false );

        throw std::runtime_error( "cannot read " + aPcb.string() + ": " + utf8( e.What() ) );
    }

    if( !board )
    {
        if( ownsProject )
            mgr.UnloadProject( project, false );

        throw std::runtime_error( "cannot read " + aPcb.string() );
    }

    if( project && board->GetProject() != project )
        board->SetProject( project, true );

    return std::shared_ptr<BOARD>( board.release(),
                                   [project, ownsProject]( BOARD* aBoard )
                                   {
                                       aBoard->ClearProject();
                                       delete aBoard;

                                       if( ownsProject )
                                           Pgm().GetSettingsManager().UnloadProject( project, false );
                                   } );
}


MB_LIVE MbLoadLive( const MB_SYSTEM& aSystem )
{
    MB_LIVE live;

    for( const MB_MODULE& module : aSystem.modules )
    {
        MB_LIVE_MODULE& m = live[module.name];
        m.pcb = module.PcbPath( aSystem.base_directory );

        try
        {
            std::shared_ptr<BOARD> board = MbLoadChildBoard( m.pcb );
            m.entries = MbDiscoverEntries( *board );
            m.thickness_mm = pcbIUScale.IUTomm( board->GetDesignSettings().GetBoardThickness() );
            m.loaded = true;
        }
        catch( const std::exception& e )
        {
            m.error = e.what();
        }
    }

    return live;
}


MB_MODULE MbCreateModule( const MB_SYSTEM& aSystem, const std::filesystem::path& aProject,
                          const std::string& aName )
{
    MB_MODULE module;
    module.uuid = MbNewUuid();
    module.name = aName;

    std::error_code ec;
    std::filesystem::path rel = std::filesystem::relative( aProject, aSystem.base_directory, ec );
    module.project = ( ec || rel.empty() ? aProject : rel ).generic_string();

    std::shared_ptr<BOARD> board = MbLoadChildBoard( module.PcbPath( aSystem.base_directory ) );
    module.entries = MbDiscoverEntries( *board );

    // Place the new block to the right of the existing ones.
    for( const MB_MODULE& other : aSystem.modules )
        module.x_mm = std::max( module.x_mm, other.x_mm + other.width_mm + 60.0 );

    module.y_mm = 30.0;

    if( aSystem.modules.empty() )
        module.x_mm = 30.0;

    return module;
}


int MbApplyUpdateChildren( MB_SYSTEM& aSystem, const std::vector<MB_ECO_ACTION>& aActions,
                           REPORTER* aReporter )
{
    std::map<std::string, std::vector<const MB_ECO_ACTION*>> byModule;

    for( const MB_ECO_ACTION& action : aActions )
    {
        if( action.enabled && !action.IsImport() )
            byModule[action.module].push_back( &action );
    }

    int applied = 0;

    for( const auto& [moduleName, actions] : byModule )
    {
        MB_MODULE* module = aSystem.FindModule( moduleName );

        if( !module )
            continue;

        const std::filesystem::path pcb = module->PcbPath( aSystem.base_directory );

        // Refuse to write a board somebody has open: their editor would overwrite us (or we them).
        LOCKFILE lock( wxString::FromUTF8( pcb.string() ) );

        if( !lock.Valid() )
        {
            if( aReporter )
            {
                aReporter->Report( wxString::Format( _( "Skipped %s: it is open in another editor (%s). "
                                                        "Close it and run Update Child Boards again." ),
                                                     wxString::FromUTF8( pcb.string() ), lock.GetUsername() ),
                                   RPT_SEVERITY_ERROR );
            }

            continue;
        }

        std::shared_ptr<BOARD> board = MbLoadChildBoard( pcb );
        int                    changed = 0;
        std::vector<std::tuple<std::string, std::string, wxString>> expected;   // ref, pin, net

        for( const MB_ECO_ACTION* action : actions )
        {
            FOOTPRINT* fp = board->FindFootprintByReference( wxString::FromUTF8( action->entry ) );
            PAD*       pad = nullptr;

            if( fp )
            {
                for( PAD* candidate : fp->Pads() )
                {
                    if( utf8( candidate->GetNumber() ) == action->pin )
                    {
                        pad = candidate;
                        break;
                    }
                }
            }

            if( !pad )
            {
                if( aReporter )
                {
                    aReporter->Report( wxString::Format( _( "Skipped: %s (pad not found)" ),
                                                         wxString::FromUTF8( action->Describe() ) ),
                                       RPT_SEVERITY_WARNING );
                }

                continue;
            }

            const wxString target = wxString::FromUTF8( action->after );

            // The preview was planned against an older board if the pad no longer carries the
            // net it showed; skip rather than overwrite a newer edit.
            const wxString current = pad->GetNetname();
            const bool     currentOpen = current.IsEmpty() || current.AfterLast( '/' ).StartsWith( wxT( "unconnected-(" ) );
            const bool     stale = action->kind == MB_ECO_KIND::RENAME_NET
                                       ? utf8( current ) != action->before
                                       : !currentOpen;

            if( stale )
            {
                if( aReporter )
                {
                    aReporter->Report( wxString::Format( _( "Skipped: %s (the board changed since the preview: "
                                                            "pad now on %s)" ),
                                                         wxString::FromUTF8( action->Describe() ),
                                                         current.IsEmpty() ? _( "no net" ) : current ),
                                       RPT_SEVERITY_WARNING );
                }

                continue;
            }

            expected.emplace_back( action->entry, action->pin, target );

            if( action->kind == MB_ECO_KIND::RENAME_NET && pad->GetNet()
                && pad->GetNetCode() > 0 && !board->FindNet( target ) )
            {
                // Rename the whole child net, the way the net inspector does it.
                NETINFO_ITEM* net = pad->GetNet();
                std::vector<BOARD_CONNECTED_ITEM*> members;

                for( BOARD_CONNECTED_ITEM* item : board->AllConnectedItems() )
                {
                    if( item->GetNet() == net )
                        members.push_back( item );
                }

                board->Remove( net );
                net->SetNetname( target );
                board->Add( net );

                for( BOARD_CONNECTED_ITEM* item : members )
                    item->SetNet( net );
            }
            else
            {
                // No net on the pad, or the target name already exists on this board: move only
                // this pad onto the (possibly new) net.
                pad->SetNet( board->FindOrAddNet( target ) );
            }

            changed++;
            applied++;

            if( aReporter )
                aReporter->Report( wxString::FromUTF8( action->Describe() ), RPT_SEVERITY_ACTION );
        }

        if( changed )
        {
            // Write a staged copy, read it back and check every changed pad, keep the previous
            // board as <name>.kicad_pcb-bak, then move the staged copy into place.
            const std::filesystem::path staged = pcb.string() + ".mb-staged";
            PCB_IO_MGR::Save( PCB_IO_MGR::KICAD_SEXP, wxString::FromUTF8( staged.string() ), *board );

            std::unique_ptr<BOARD> check = PCB_IO_MGR::Load( PCB_IO_MGR::KICAD_SEXP,
                                                             wxString::FromUTF8( staged.string() ) );
            bool verified = check != nullptr;

            for( const auto& [ref, pin, net] : expected )
            {
                FOOTPRINT* fp = check ? check->FindFootprintByReference( wxString::FromUTF8( ref ) ) : nullptr;
                bool       found = false;

                for( PAD* p : fp ? fp->Pads() : std::deque<PAD*>() )
                    found |= utf8( p->GetNumber() ) == pin && p->GetNetname() == net;

                verified &= found;
            }

            std::error_code ec;

            if( !verified )
            {
                std::filesystem::remove( staged, ec );
                throw std::runtime_error( "verification of the staged " + pcb.string()
                                          + " failed; the board was not changed" );
            }

            std::filesystem::copy_file( pcb, pcb.string() + "-bak",
                                        std::filesystem::copy_options::overwrite_existing, ec );
            std::filesystem::rename( staged, pcb, ec );

            if( ec )
                throw std::runtime_error( "cannot replace " + pcb.string() + ": " + ec.message() );

            // Refresh the snapshot from what was really written.
            std::shared_ptr<BOARD> saved = MbLoadChildBoard( pcb );
            std::vector<MB_ENTRY>  entries = MbDiscoverEntries( *saved );

            for( MB_ENTRY& entry : module->entries )
            {
                for( const MB_ENTRY& fresh : entries )
                {
                    if( fresh.ref == entry.ref )
                        entry.pins = fresh.pins;
                }
            }

            if( aReporter )
            {
                aReporter->Report( wxString::Format( _( "Saved %s (%d change(s))" ),
                                                     wxString::FromUTF8( pcb.string() ), changed ),
                                   RPT_SEVERITY_INFO );
            }
        }
    }

    return applied;
}
