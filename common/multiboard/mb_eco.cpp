/*
 * This program source code file is part of Backplane KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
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

#include <multiboard/mb_eco.h>
#include <multiboard/mb_discovery.h>

#include <json_common.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>

namespace MULTIBOARD
{

namespace
{

std::string ReadFile( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath, std::ios::binary );
    if( !in )
        return {};
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

bool WriteFileAtomic( const std::filesystem::path& aPath, const std::string& aContent )
{
    const auto tmp = std::filesystem::path( aPath.string() + ".mb-eco.tmp" );
    {
        std::ofstream out( tmp, std::ios::binary | std::ios::trunc );
        if( !out )
            return false;
        out << aContent;
        out.flush();
        if( !out )
            return false;
    }
    std::error_code ec;
    std::filesystem::rename( tmp, aPath, ec );
    return !ec;
}

// Find matching closing parenthesis for '(' at aOpenPos
size_t FindMatchingParen( const std::string& aText, size_t aOpenPos )
{
    int  depth = 0;
    bool inStr = false;
    for( size_t i = aOpenPos; i < aText.size(); ++i )
    {
        char c = aText[i];
        if( inStr )
        {
            if( c == '\\' && i + 1 < aText.size() )
                ++i;
            else if( c == '"' )
                inStr = false;
        }
        else
        {
            if( c == '"' )
                inStr = true;
            else if( c == '(' )
                ++depth;
            else if( c == ')' )
            {
                --depth;
                if( depth == 0 )
                    return i;
            }
        }
    }
    return std::string::npos;
}

std::string EscapeSExprString( const std::string& aStr )
{
    std::string out;
    out.reserve( aStr.size() );
    for( char c : aStr )
    {
        if( c == '\\' || c == '"' )
            out.push_back( '\\' );
        else if( c == '\n' || c == '\r' )
            continue;
        out.push_back( c );
    }
    return out;
}

// Update a specific footprint's pad net in a native .kicad_pcb S-expression file
// while preserving 100% upstream-compatible KiCad format.
bool UpdatePcbPadNet( const std::filesystem::path& aPcbPath, const std::string& aConnectorRef,
                      const std::string& aPinNumber, const std::string& aNewNetName,
                      std::string& aError )
{
    const std::string escapedNet = EscapeSExprString( aNewNetName );
    std::string text = ReadFile( aPcbPath );
    if( text.empty() )
    {
        aError = "Could not read PCB file: " + aPcbPath.string();
        return false;
    }

    // 1. Find existing net id for aNewNetName, or allocate a new one
    std::regex netDeclRe( R"RE(\(net\s+(\d+)\s+"([^"]*)"\))RE" );
    int        maxNetId = 0;
    int        targetNetId = -1;
    size_t     lastNetDeclEnd = std::string::npos;

    for( std::sregex_iterator it( text.begin(), text.end(), netDeclRe ), end; it != end; ++it )
    {
        int         nid = std::stoi( ( *it )[1].str() );
        std::string nname = ( *it )[2].str();
        maxNetId = std::max( maxNetId, nid );
        if( nname == aNewNetName )
            targetNetId = nid;
        // Only track top-level net declarations (before first footprint)
        size_t pos = static_cast<size_t>( it->position() );
        size_t firstFp = text.find( "(footprint " );
        if( firstFp == std::string::npos || pos < firstFp )
            lastNetDeclEnd = pos + static_cast<size_t>( it->length() );
    }

    if( targetNetId < 0 )
    {
        targetNetId = maxNetId + 1;
        std::string newDecl = "\n\t(net " + std::to_string( targetNetId ) + " \"" + escapedNet + "\")";
        if( lastNetDeclEnd != std::string::npos )
            text.insert( lastNetDeclEnd, newDecl );
        else
        {
            size_t firstFp = text.find( "(footprint " );
            if( firstFp != std::string::npos )
                text.insert( firstFp, newDecl + "\n\t" );
        }
    }

    // 2. Locate the (footprint ...) block containing (property "Reference" "<aConnectorRef>"
    //    or (fp_text reference "<aConnectorRef>"
    size_t searchPos = 0;
    while( true )
    {
        size_t fpStart = text.find( "(footprint ", searchPos );
        if( fpStart == std::string::npos )
        {
            aError = "Connector footprint '" + aConnectorRef + "' not found in " + aPcbPath.string();
            return false;
        }
        size_t fpEnd = FindMatchingParen( text, fpStart );
        if( fpEnd == std::string::npos )
        {
            aError = "Malformed footprint S-expression in " + aPcbPath.string();
            return false;
        }

        std::string fpBlock = text.substr( fpStart, fpEnd - fpStart + 1 );
        const std::string propNeedle = "(property \"Reference\" \"" + aConnectorRef + "\"";
        const std::string legacyNeedle = "(fp_text reference \"" + aConnectorRef + "\"";
        const std::string legacyBare = "(fp_text reference " + aConnectorRef + " ";

        if( fpBlock.find( propNeedle ) != std::string::npos
            || fpBlock.find( legacyNeedle ) != std::string::npos
            || fpBlock.find( legacyBare ) != std::string::npos )
        {
            // Find the (pad "<aPinNumber>" ...) inside fpBlock
            size_t padSearch = 0;
            bool   updatedAny = false;
            const std::string padNeedle = "(pad \"" + aPinNumber + "\"";

            while( true )
            {
                size_t padStart = fpBlock.find( padNeedle, padSearch );
                if( padStart == std::string::npos )
                    break;
                size_t padEnd = FindMatchingParen( fpBlock, padStart );
                if( padEnd == std::string::npos )
                    break;

                std::string padBlock = fpBlock.substr( padStart, padEnd - padStart + 1 );
                const std::string newNetExpr =
                        "(net " + std::to_string( targetNetId ) + " \"" + escapedNet + "\")";

                size_t netPos = padBlock.find( "(net " );
                if( netPos != std::string::npos )
                {
                    size_t netEnd = FindMatchingParen( padBlock, netPos );
                    if( netEnd != std::string::npos )
                    {
                        padBlock.replace( netPos, netEnd - netPos + 1, newNetExpr );
                        fpBlock.replace( padStart, padEnd - padStart + 1, padBlock );
                        updatedAny = true;
                    }
                }
                else
                {
                    // Insert (net ...) before closing ')' of pad
                    padBlock.insert( padBlock.size() - 1, " " + newNetExpr );
                    fpBlock.replace( padStart, padEnd - padStart + 1, padBlock );
                    updatedAny = true;
                }

                padSearch = padStart + padBlock.size();
            }

            if( !updatedAny )
            {
                aError = "Pad '" + aPinNumber + "' not found on '" + aConnectorRef + "' in "
                         + aPcbPath.string();
                return false;
            }

            text.replace( fpStart, fpEnd - fpStart + 1, fpBlock );
            if( !WriteFileAtomic( aPcbPath, text ) )
            {
                aError = "Failed writing updated PCB file: " + aPcbPath.string();
                return false;
            }
            return true;
        }

        searchPos = fpEnd + 1;
    }
}

} // namespace

std::vector<MB_ECO_ACTION> ComputeImportEco( const MB_SCHEMATIC& aSchematic )
{
    std::vector<MB_ECO_ACTION> actions;
    int                        nextId = 1;
    auto                       makeId = [&]() { return "ECO_IMP_" + std::to_string( nextId++ ); };

    for( const auto& mod : aSchematic.modules )
    {
        const auto pcbPath = aSchematic.ResolvePath( mod.pcb_path );
        const auto schPath = aSchematic.ResolvePath( mod.sch_path );
        if( pcbPath.empty() || !std::filesystem::exists( pcbPath ) )
            continue;

        const MB_MODULE live = DiscoverChildModule( pcbPath, aSchematic.base_dir, mod.id );

        // 1. Check added or modified entries
        for( const auto& liveEntry : live.entries )
        {
            const MB_BOARD_ENTRY* oldEntry = mod.FindEntry( liveEntry.reference );
            if( !oldEntry )
            {
                MB_ECO_ACTION act;
                act.id = makeId();
                act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                act.category = "Add Board Entry";
                act.module_id = mod.id;
                act.target = liveEntry.reference;
                act.old_value = "(none)";
                act.new_value = liveEntry.reference + " (" + std::to_string( liveEntry.pins.size() )
                                + " pins)";
                act.description = "Add newly discovered connector " + liveEntry.reference + " to "
                                  + mod.id;
                actions.push_back( std::move( act ) );
                continue;
            }

            if( oldEntry->pins.size() != liveEntry.pins.size() )
            {
                MB_ECO_ACTION act;
                act.id = makeId();
                act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                act.category = "Update Pin Count";
                act.module_id = mod.id;
                act.target = liveEntry.reference;
                act.old_value = std::to_string( oldEntry->pins.size() ) + " pins";
                act.new_value = std::to_string( liveEntry.pins.size() ) + " pins";
                act.description = "Update pin count of " + mod.id + ":" + liveEntry.reference;
                actions.push_back( std::move( act ) );
            }

            for( const auto& livePin : liveEntry.pins )
            {
                const MB_PIN* oldPin = oldEntry->FindPin( livePin.number );
                if( !oldPin )
                {
                    MB_ECO_ACTION act;
                    act.id = makeId();
                    act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                    act.category = "Add Pin";
                    act.module_id = mod.id;
                    act.target = liveEntry.reference + "." + livePin.number;
                    act.old_value = "(none)";
                    act.new_value = livePin.net_name;
                    act.description = "Add pin " + liveEntry.reference + "." + livePin.number
                                      + " (" + livePin.net_name + ") to " + mod.id;
                    actions.push_back( std::move( act ) );
                }
                else if( oldPin->net_name != livePin.net_name )
                {
                    MB_ECO_ACTION act;
                    act.id = makeId();
                    act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                    act.category = "Update Pin Net";
                    act.module_id = mod.id;
                    act.target = liveEntry.reference + "." + livePin.number;
                    act.old_value = oldPin->net_name.empty() ? "(unconnected)" : oldPin->net_name;
                    act.new_value = livePin.net_name.empty() ? "(unconnected)" : livePin.net_name;
                    act.description = "Sync net on " + mod.id + ":" + liveEntry.reference + "."
                                      + livePin.number + " from child PCB";
                    actions.push_back( std::move( act ) );
                }
            }

            if( std::abs( oldEntry->x_mm - liveEntry.x_mm ) > 0.05
                || std::abs( oldEntry->y_mm - liveEntry.y_mm ) > 0.05
                || std::abs( oldEntry->rot_deg - liveEntry.rot_deg ) > 0.1 )
            {
                MB_ECO_ACTION act;
                act.id = makeId();
                act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                act.category = "Update Connector Position";
                act.module_id = mod.id;
                act.target = liveEntry.reference;
                act.old_value = "(" + std::to_string( oldEntry->x_mm ) + ", "
                                + std::to_string( oldEntry->y_mm ) + ")";
                act.new_value = "(" + std::to_string( liveEntry.x_mm ) + ", "
                                + std::to_string( liveEntry.y_mm ) + ")";
                act.description = "Update connector 3D mating coordinates for " + mod.id + ":"
                                  + liveEntry.reference;
                actions.push_back( std::move( act ) );
            }
        }

        // 2. Removed entries
        for( const auto& oldEntry : mod.entries )
        {
            if( !live.FindEntry( oldEntry.reference ) )
            {
                MB_ECO_ACTION act;
                act.id = makeId();
                act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
                act.category = "Remove Board Entry";
                act.module_id = mod.id;
                act.target = oldEntry.reference;
                act.old_value = oldEntry.reference;
                act.new_value = "(removed)";
                act.description = "Remove deleted connector " + oldEntry.reference + " from "
                                  + mod.id;
                actions.push_back( std::move( act ) );
            }
        }

        // 3. Stale source hash refresh
        if( !live.source_hash.empty() && live.source_hash != mod.source_hash )
        {
            MB_ECO_ACTION act;
            act.id = makeId();
            act.direction = ECO_DIRECTION::IMPORT_FROM_CHILD;
            act.category = "Refresh Board Snapshot";
            act.module_id = mod.id;
            act.target = mod.id;
            act.old_value = mod.source_hash.empty() ? "(none)" : mod.source_hash.substr( 0, 8 );
            act.new_value = live.source_hash.substr( 0, 8 );
            act.description = "Update recorded child board fingerprint for " + mod.id;
            actions.push_back( std::move( act ) );
        }
    }

    return actions;
}

std::vector<MB_ECO_ACTION> ComputePushEco( const MB_SCHEMATIC& aSchematic )
{
    std::vector<MB_ECO_ACTION> actions;
    int                        nextId = 1;
    auto                       makeId = [&]() { return "ECO_PUSH_" + std::to_string( nextId++ ); };

    for( const auto& conn : aSchematic.connections )
    {
        const MB_MODULE* toMod = aSchematic.FindModule( conn.to_module );
        if( !toMod )
            continue;
        const auto pcbPath = aSchematic.ResolvePath( toMod->pcb_path );
        if( pcbPath.empty() || !std::filesystem::exists( pcbPath ) )
            continue;

        const MB_MODULE       liveTo = DiscoverChildModule( pcbPath, aSchematic.base_dir, toMod->id );
        const MB_BOARD_ENTRY* liveEntry = liveTo.FindEntry( conn.to_entry );
        if( !liveEntry )
            continue;

        for( const auto& pm : conn.pin_mappings )
        {
            const std::string desiredNet = !pm.system_net.empty() ? pm.system_net : pm.from_net;
            if( desiredNet.empty() )
                continue;

            const MB_PIN* livePin = liveEntry->FindPin( pm.to_pin );
            if( !livePin )
                continue;

            if( livePin->net_name != desiredNet )
            {
                // Do not overwrite valid directional crossover pairs (e.g. UART_TX <-> UART_RX)
                // unless the user explicitly swapped pins.
                auto isTxRxPair = []( const std::string& a, const std::string& b )
                {
                    auto endsWith = []( const std::string& s, const std::string& suf )
                    { return s.size() >= suf.size() && s.compare( s.size() - suf.size(), suf.size(), suf ) == 0; };
                    return ( endsWith( a, "_TX" ) && endsWith( b, "_RX" )
                             && a.substr( 0, a.size() - 3 ) == b.substr( 0, b.size() - 3 ) )
                           || ( endsWith( a, "_RX" ) && endsWith( b, "_TX" )
                                && a.substr( 0, a.size() - 3 ) == b.substr( 0, b.size() - 3 ) )
                           || ( a == "TX" && b == "RX" ) || ( a == "RX" && b == "TX" );
                };
                if( !pm.swapped && isTxRxPair( livePin->net_name, desiredNet ) )
                    continue;

                MB_ECO_ACTION act;
                act.id = makeId();
                act.direction = ECO_DIRECTION::UPDATE_CHILD_BOARD;
                act.category = pm.swapped ? "Push Pin-Swap Net" : "Propagate System Net";
                act.module_id = conn.to_module;
                act.target = conn.to_entry + "." + pm.to_pin;
                act.old_value = livePin->net_name.empty() ? "(unconnected)" : livePin->net_name;
                act.new_value = desiredNet;
                act.description = "Update pad " + conn.to_entry + "." + pm.to_pin + " on "
                                  + conn.to_module + " to net '" + desiredNet + "' (from "
                                  + conn.id + ")";
                actions.push_back( std::move( act ) );
            }
        }
    }

    return actions;
}

MB_ECO_RESULT ApplyEcoActions( MB_SCHEMATIC& aSchematic, const std::vector<MB_ECO_ACTION>& aActions )
{
    MB_ECO_RESULT result;

    // Cache live discoveries per module for import actions
    std::map<std::string, MB_MODULE> liveCache;
    auto getLive = [&]( const MB_MODULE& mod ) -> const MB_MODULE*
    {
        auto it = liveCache.find( mod.id );
        if( it != liveCache.end() )
            return &it->second;
        const auto pcbPath = aSchematic.ResolvePath( mod.pcb_path );
        if( pcbPath.empty() || !std::filesystem::exists( pcbPath ) )
            return nullptr;
        auto [ins, ok] = liveCache.emplace(
                mod.id, DiscoverChildModule( pcbPath, aSchematic.base_dir, mod.id ) );
        return &ins->second;
    };

    for( const auto& act : aActions )
    {
        if( !act.enabled )
        {
            ++result.skipped_count;
            continue;
        }

        MB_MODULE* mod = aSchematic.FindModule( act.module_id );
        if( !mod )
        {
            result.errors.push_back( "Module not found: " + act.module_id );
            continue;
        }

        if( act.direction == ECO_DIRECTION::IMPORT_FROM_CHILD )
        {
            const MB_MODULE* live = getLive( *mod );
            if( !live )
            {
                result.errors.push_back( "Child PCB missing for module: " + act.module_id );
                continue;
            }

            if( act.category == "Add Board Entry" )
            {
                if( const auto* le = live->FindEntry( act.target ) )
                {
                    if( !mod->FindEntry( act.target ) )
                        mod->entries.push_back( *le );
                    ++result.applied_count;
                    result.log.push_back( "Imported entry " + act.module_id + ":" + act.target );
                }
            }
            else if( act.category == "Remove Board Entry" )
            {
                auto& es = mod->entries;
                es.erase( std::remove_if( es.begin(), es.end(),
                                          [&]( const MB_BOARD_ENTRY& e )
                                          { return e.reference == act.target; } ),
                          es.end() );
                ++result.applied_count;
                result.log.push_back( "Removed entry " + act.module_id + ":" + act.target );
            }
            else if( act.category == "Update Pin Count" || act.category == "Update Connector Position" )
            {
                if( const auto* le = live->FindEntry( act.target ) )
                {
                    if( auto* oe = mod->FindEntry( act.target ) )
                        *oe = *le;
                    ++result.applied_count;
                    result.log.push_back( "Updated entry " + act.module_id + ":" + act.target );
                }
            }
            else if( act.category == "Update Pin Net" || act.category == "Add Pin" )
            {
                const auto dot = act.target.find( '.' );
                if( dot != std::string::npos )
                {
                    const std::string ref = act.target.substr( 0, dot );
                    const std::string pnum = act.target.substr( dot + 1 );
                    const auto*       le = live->FindEntry( ref );
                    auto*             oe = mod->FindEntry( ref );
                    if( le && oe )
                    {
                        if( const auto* lp = le->FindPin( pnum ) )
                        {
                            if( auto* op = oe->FindPin( pnum ) )
                                *op = *lp;
                            else
                                oe->pins.push_back( *lp );

                            // Also refresh matching connection pin mappings
                            for( auto& conn : aSchematic.connections )
                            {
                                for( auto& pm : conn.pin_mappings )
                                {
                                    if( conn.from_module == mod->id && conn.from_entry == ref
                                        && pm.from_pin == pnum )
                                    {
                                        pm.from_net = lp->net_name;
                                    }
                                    if( conn.to_module == mod->id && conn.to_entry == ref
                                        && pm.to_pin == pnum )
                                    {
                                        pm.to_net = lp->net_name;
                                    }
                                }
                            }
                            ++result.applied_count;
                            result.log.push_back( "Synced pin " + act.module_id + ":" + act.target
                                                  + " -> " + lp->net_name );
                        }
                    }
                }
            }
            else if( act.category == "Refresh Board Snapshot" )
            {
                mod->source_hash = live->source_hash;
                mod->board_w_mm = live->board_w_mm;
                mod->board_h_mm = live->board_h_mm;
                mod->board_thickness_mm = live->board_thickness_mm;
                ++result.applied_count;
                result.log.push_back( "Refreshed snapshot hash for " + act.module_id );
            }
        }
        else // ECO_DIRECTION::UPDATE_CHILD_BOARD
        {
            const auto dot = act.target.find( '.' );
            if( dot == std::string::npos )
            {
                result.errors.push_back( "Invalid ECO target: " + act.target );
                continue;
            }
            const std::string ref = act.target.substr( 0, dot );
            const std::string pnum = act.target.substr( dot + 1 );
            const auto        pcbPath = aSchematic.ResolvePath( mod->pcb_path );
            const auto        schPath = aSchematic.ResolvePath( mod->sch_path );

            // Concurrency / stale-file guard: refuse push write if child PCB changed on disk
            // since last sync/preview so concurrent edits are never silently clobbered.
            if( !mod->source_hash.empty() )
            {
                const std::string liveHash = ComputeChildSourceHash( pcbPath, schPath );
                if( liveHash != mod->source_hash )
                {
                    result.errors.push_back( "Stale child board '" + mod->id
                                             + "': file changed on disk since ECO preview ("
                                             + mod->source_hash.substr( 0, 8 ) + " != "
                                             + liveHash.substr( 0, 8 ) + "); aborted write." );
                    continue;
                }
            }

            std::string err;
            if( UpdatePcbPadNet( pcbPath, ref, pnum, act.new_value, err ) )
            {
                // Update in-memory entry & connection mappings & refresh hash
                if( auto* entry = mod->FindEntry( ref ) )
                {
                    if( auto* pin = entry->FindPin( pnum ) )
                    {
                        pin->net_name = act.new_value;
                        pin->electrical_type = ClassifyNetElectricalType( act.new_value );
                    }
                }
                for( auto& conn : aSchematic.connections )
                {
                    for( auto& pm : conn.pin_mappings )
                    {
                        if( conn.to_module == mod->id && conn.to_entry == ref && pm.to_pin == pnum )
                            pm.to_net = act.new_value;
                        if( conn.from_module == mod->id && conn.from_entry == ref
                            && pm.from_pin == pnum )
                            pm.from_net = act.new_value;
                    }
                }
                mod->source_hash =
                        ComputeChildSourceHash( pcbPath, aSchematic.ResolvePath( mod->sch_path ) );
                ++result.applied_count;
                result.log.push_back( "Updated child PCB " + mod->id + ":" + act.target + " -> "
                                      + act.new_value );
            }
            else
            {
                result.errors.push_back( err );
            }
        }
    }

    return result;
}

std::string FormatEcoActionsJson( const std::vector<MB_ECO_ACTION>& aActions )
{
    nlohmann::json arr = nlohmann::json::array();
    for( const auto& a : aActions )
    {
        arr.push_back( { { "id", a.id },
                         { "enabled", a.enabled },
                         { "direction", a.direction == ECO_DIRECTION::IMPORT_FROM_CHILD
                                                ? "import_from_child"
                                                : "update_child_board" },
                         { "category", a.category },
                         { "module", a.module_id },
                         { "target", a.target },
                         { "old_value", a.old_value },
                         { "new_value", a.new_value },
                         { "description", a.description } } );
    }
    return nlohmann::json{ { "schema", "kicad_multiboard_eco_v1" },
                           { "action_count", aActions.size() },
                           { "actions", arr } }
                   .dump( 2 )
           + "\n";
}

} // namespace MULTIBOARD
