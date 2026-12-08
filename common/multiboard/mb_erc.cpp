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

#include <multiboard/mb_erc.h>
#include <multiboard/mb_discovery.h>

#include <json_common.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <set>
#include <sstream>

namespace MULTIBOARD
{

namespace
{

std::string NormalizeNet( const std::string& aNet )
{
    std::string s = aNet;
    while( !s.empty() && s.front() == '/' )
        s.erase( s.begin() );
    std::transform( s.begin(), s.end(), s.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
    return s;
}

bool IsUnconnectedNet( const std::string& aNet )
{
    if( aNet.empty() )
        return true;
    const std::string n = NormalizeNet( aNet );
    return n.rfind( "UNCONNECTED-", 0 ) == 0 || n == "NC" || n == "N/C" || n == "NO_CONNECT";
}

bool IsPowerType( PIN_ELECTRICAL_TYPE aT )
{
    return aT == PIN_ELECTRICAL_TYPE::POWER_IN || aT == PIN_ELECTRICAL_TYPE::POWER_OUT;
}

bool IsGroundType( PIN_ELECTRICAL_TYPE aT )
{
    return aT == PIN_ELECTRICAL_TYPE::GROUND;
}

// Known compatible directional signal pairs across boards (e.g. UART TX <-> RX)
bool AreCompatibleDirectionalNets( const std::string& aNetA, const std::string& aNetB )
{
    const std::string a = NormalizeNet( aNetA );
    const std::string b = NormalizeNet( aNetB );
    if( a == b )
        return true;

    auto stripSuffix = []( const std::string& s, const std::string& suf ) -> std::string
    {
        if( s.size() > suf.size() && s.compare( s.size() - suf.size(), suf.size(), suf ) == 0 )
            return s.substr( 0, s.size() - suf.size() );
        return {};
    };

    // Allow TX <-> RX on the same bus prefix (e.g. UART_TX <-> UART_RX)
    const std::string aTx = stripSuffix( a, "_TX" );
    const std::string bRx = stripSuffix( b, "_RX" );
    if( !aTx.empty() && aTx == bRx )
        return true;

    const std::string aRx = stripSuffix( a, "_RX" );
    const std::string bTx = stripSuffix( b, "_TX" );
    if( !aRx.empty() && aRx == bTx )
        return true;

    if( ( a == "TX" && b == "RX" ) || ( a == "RX" && b == "TX" ) )
        return true;

    return false;
}

std::string CsvEscape( const std::string& aVal )
{
    if( aVal.find_first_of( ",\"\n\r" ) == std::string::npos )
        return aVal;
    std::string out = "\"";
    for( char c : aVal )
    {
        if( c == '"' )
            out += "\"\"";
        else
            out.push_back( c );
    }
    out.push_back( '"' );
    return out;
}

} // namespace

std::vector<MB_ERC_VIOLATION> RunCrossBoardErc( MB_SCHEMATIC& aSchematic, bool aCheckStaleOnDisk )
{
    std::vector<MB_ERC_VIOLATION> violations;

    // 1. Check STALE_CHILD_BOARD for every module
    if( aCheckStaleOnDisk )
    {
        for( const auto& mod : aSchematic.modules )
        {
            const auto pcbPath = aSchematic.ResolvePath( mod.pcb_path );
            const auto schPath = aSchematic.ResolvePath( mod.sch_path );
            if( ( !pcbPath.empty() && std::filesystem::exists( pcbPath ) )
                || ( !schPath.empty() && std::filesystem::exists( schPath ) ) )
            {
                const std::string liveHash = ComputeChildSourceHash( pcbPath, schPath );
                if( !mod.source_hash.empty() && liveHash != mod.source_hash )
                {
                    MB_ERC_VIOLATION v;
                    v.severity = ERC_SEVERITY::WARNING;
                    v.code = ERC_CODE::STALE_CHILD_BOARD;
                    v.from_module = mod.id;
                    v.message = "Child board '" + mod.id
                                + "' has changed on disk since last sync (recorded "
                                + mod.source_hash.substr( 0, 8 ) + ", current "
                                + liveHash.substr( 0, 8 ) + "). Run Import Changes (ECO).";
                    violations.push_back( std::move( v ) );
                }
            }
        }
    }

    // 2. Check every connection
    for( auto& conn : aSchematic.connections )
    {
        const MB_MODULE*      fromMod = aSchematic.FindModule( conn.from_module );
        const MB_MODULE*      toMod = aSchematic.FindModule( conn.to_module );
        const MB_BOARD_ENTRY* fromEntry = fromMod ? fromMod->FindEntry( conn.from_entry ) : nullptr;
        const MB_BOARD_ENTRY* toEntry = toMod ? toMod->FindEntry( conn.to_entry ) : nullptr;

        if( !fromEntry || !toEntry )
        {
            MB_ERC_VIOLATION v;
            v.severity = ERC_SEVERITY::ERROR;
            v.code = ERC_CODE::UNCONNECTED_MATING_PIN;
            v.connection_id = conn.id;
            v.from_module = conn.from_module;
            v.from_entry = conn.from_entry;
            v.to_module = conn.to_module;
            v.to_entry = conn.to_entry;
            v.message = "Connection '" + conn.id + "' references missing board entry ("
                        + conn.from_module + ":" + conn.from_entry + " -> " + conn.to_module + ":"
                        + conn.to_entry + ").";
            violations.push_back( std::move( v ) );
            continue;
        }

        // Check PIN_COUNT_MISMATCH (for Direct and Cable connections where 1:1 mating is expected)
        if( fromEntry->pins.size() != toEntry->pins.size() && conn.type != CONN_TYPE::WIRE
            && conn.type != CONN_TYPE::HARNESS )
        {
            MB_ERC_VIOLATION v;
            v.severity = ERC_SEVERITY::ERROR;
            v.code = ERC_CODE::PIN_COUNT_MISMATCH;
            v.connection_id = conn.id;
            v.from_module = conn.from_module;
            v.from_entry = conn.from_entry;
            v.to_module = conn.to_module;
            v.to_entry = conn.to_entry;
            v.message = "Pin count mismatch on " + conn.id + ": " + conn.from_module + ":"
                        + conn.from_entry + " has " + std::to_string( fromEntry->pins.size() )
                        + " pins, but " + conn.to_module + ":" + conn.to_entry + " has "
                        + std::to_string( toEntry->pins.size() ) + " pins.";
            violations.push_back( std::move( v ) );
        }

        // Refresh mapping net names from entries if empty, and reset statuses
        std::set<std::string> mappedFromPins;
        std::set<std::string> mappedToPins;
        for( auto& pm : conn.pin_mappings )
        {
            pm.status = ERC_CODE::OK;
            mappedFromPins.insert( pm.from_pin );
            mappedToPins.insert( pm.to_pin );
            if( pm.from_net.empty() )
            {
                if( const MB_PIN* fp = fromEntry->FindPin( pm.from_pin ) )
                    pm.from_net = fp->net_name;
            }
            if( pm.to_net.empty() )
            {
                if( const MB_PIN* tp = toEntry->FindPin( pm.to_pin ) )
                    pm.to_net = tp->net_name;
            }
        }

        // Check REVERSED_PINOUT: if reversing the mapping (i <-> N-1-i) strictly improves net matches
        // and currently there are multiple mismatches/shorts.
        if( conn.pin_mappings.size() >= 2 )
        {
            size_t forwardMatches = 0;
            size_t reverseMatches = 0;
            const size_t n = conn.pin_mappings.size();
            for( size_t i = 0; i < n; ++i )
            {
                const std::string fn = NormalizeNet( conn.pin_mappings[i].from_net );
                const std::string tn = NormalizeNet( conn.pin_mappings[i].to_net );
                const std::string revTn = NormalizeNet( conn.pin_mappings[n - 1 - i].to_net );
                if( !fn.empty() && !tn.empty() && AreCompatibleDirectionalNets( fn, tn ) )
                    ++forwardMatches;
                if( !fn.empty() && !revTn.empty() && AreCompatibleDirectionalNets( fn, revTn ) )
                    ++reverseMatches;
            }
            if( reverseMatches > forwardMatches && reverseMatches >= ( n + 1 ) / 2 )
            {
                MB_ERC_VIOLATION v;
                v.severity = ERC_SEVERITY::ERROR;
                v.code = ERC_CODE::REVERSED_PINOUT;
                v.connection_id = conn.id;
                v.from_module = conn.from_module;
                v.from_entry = conn.from_entry;
                v.to_module = conn.to_module;
                v.to_entry = conn.to_entry;
                v.message = "Reversed connector pinout detected on " + conn.id + " ("
                            + conn.from_module + ":" + conn.from_entry + " <-> " + conn.to_module
                            + ":" + conn.to_entry + "): reversing pin order improves net matches from "
                            + std::to_string( forwardMatches ) + "/" + std::to_string( n ) + " to "
                            + std::to_string( reverseMatches ) + "/" + std::to_string( n ) + ".";
                violations.push_back( std::move( v ) );
                for( auto& pm : conn.pin_mappings )
                    pm.status = ERC_CODE::REVERSED_PINOUT;
            }
        }

        // Per-pin checks: POWER_GROUND_SHORT, NET_NAME_CONFLICT, UNCONNECTED_MATING_PIN
        for( auto& pm : conn.pin_mappings )
        {
            const bool fromNc = IsUnconnectedNet( pm.from_net );
            const bool toNc = IsUnconnectedNet( pm.to_net );

            if( fromNc != toNc )
            {
                pm.status = ERC_CODE::UNCONNECTED_MATING_PIN;
                MB_ERC_VIOLATION v;
                v.severity = ERC_SEVERITY::WARNING;
                v.code = ERC_CODE::UNCONNECTED_MATING_PIN;
                v.connection_id = conn.id;
                v.from_module = conn.from_module;
                v.from_entry = conn.from_entry;
                v.from_pin = pm.from_pin;
                v.to_module = conn.to_module;
                v.to_entry = conn.to_entry;
                v.to_pin = pm.to_pin;
                v.message = "Unconnected mating pin on " + conn.id + ": " + conn.from_module + ":"
                            + conn.from_entry + "." + pm.from_pin + " ("
                            + ( fromNc ? "NC" : pm.from_net ) + ") <-> " + conn.to_module + ":"
                            + conn.to_entry + "." + pm.to_pin + " (" + ( toNc ? "NC" : pm.to_net )
                            + ").";
                violations.push_back( std::move( v ) );
                continue;
            }

            if( fromNc && toNc )
                continue;

            const PIN_ELECTRICAL_TYPE ft = ClassifyNetElectricalType( pm.from_net );
            const PIN_ELECTRICAL_TYPE tt = ClassifyNetElectricalType( pm.to_net );

            // Critical: Power-to-Ground short across boards
            if( ( IsPowerType( ft ) && IsGroundType( tt ) )
                || ( IsGroundType( ft ) && IsPowerType( tt ) ) )
            {
                pm.status = ERC_CODE::POWER_GROUND_SHORT;
                MB_ERC_VIOLATION v;
                v.severity = ERC_SEVERITY::ERROR;
                v.code = ERC_CODE::POWER_GROUND_SHORT;
                v.connection_id = conn.id;
                v.from_module = conn.from_module;
                v.from_entry = conn.from_entry;
                v.from_pin = pm.from_pin;
                v.to_module = conn.to_module;
                v.to_entry = conn.to_entry;
                v.to_pin = pm.to_pin;
                v.message = "CRITICAL power-to-ground short across boards on " + conn.id + ": "
                            + conn.from_module + ":" + conn.from_entry + "." + pm.from_pin + " ("
                            + pm.from_net + ") shorted to " + conn.to_module + ":" + conn.to_entry
                            + "." + pm.to_pin + " (" + pm.to_net + ").";
                violations.push_back( std::move( v ) );
                continue;
            }

            // Signal / Net name conflict (distinguishing KiCad auto-generated Net-(...) rename candidates)
            if( !AreCompatibleDirectionalNets( pm.from_net, pm.to_net ) )
            {
                const bool isAutoNet = ( pm.from_net.rfind( "Net-(", 0 ) == 0
                                         || pm.to_net.rfind( "Net-(", 0 ) == 0 );
                if( pm.status == ERC_CODE::OK )
                    pm.status = ERC_CODE::NET_NAME_CONFLICT;
                MB_ERC_VIOLATION v;
                v.severity = isAutoNet ? ERC_SEVERITY::INFO
                                       : ( ( IsPowerType( ft ) || IsPowerType( tt ) )
                                                   ? ERC_SEVERITY::ERROR
                                                   : ERC_SEVERITY::WARNING );
                v.code = ERC_CODE::NET_NAME_CONFLICT;
                v.connection_id = conn.id;
                v.from_module = conn.from_module;
                v.from_entry = conn.from_entry;
                v.from_pin = pm.from_pin;
                v.to_module = conn.to_module;
                v.to_entry = conn.to_entry;
                v.to_pin = pm.to_pin;
                v.message = ( isAutoNet ? "Auto-generated net rename candidate on "
                                        : "Net conflict on " )
                            + conn.id + ": " + conn.from_module + ":" + conn.from_entry + "."
                            + pm.from_pin + " (" + pm.from_net + ") <-> " + conn.to_module + ":"
                            + conn.to_entry + "." + pm.to_pin + " (" + pm.to_net + ").";
                violations.push_back( std::move( v ) );
            }
        }

        // Check unmapped pins on either connector
        for( const auto& pin : fromEntry->pins )
        {
            if( !mappedFromPins.count( pin.number ) && !IsUnconnectedNet( pin.net_name ) )
            {
                MB_ERC_VIOLATION v;
                v.severity = ERC_SEVERITY::WARNING;
                v.code = ERC_CODE::UNCONNECTED_MATING_PIN;
                v.connection_id = conn.id;
                v.from_module = conn.from_module;
                v.from_entry = conn.from_entry;
                v.from_pin = pin.number;
                v.message = "Unmapped active pin on " + conn.from_module + ":" + conn.from_entry
                            + "." + pin.number + " (" + pin.net_name + ") in " + conn.id + ".";
                violations.push_back( std::move( v ) );
            }
        }
        for( const auto& pin : toEntry->pins )
        {
            if( !mappedToPins.count( pin.number ) && !IsUnconnectedNet( pin.net_name ) )
            {
                MB_ERC_VIOLATION v;
                v.severity = ERC_SEVERITY::WARNING;
                v.code = ERC_CODE::UNCONNECTED_MATING_PIN;
                v.connection_id = conn.id;
                v.to_module = conn.to_module;
                v.to_entry = conn.to_entry;
                v.to_pin = pin.number;
                v.message = "Unmapped active pin on " + conn.to_module + ":" + conn.to_entry + "."
                            + pin.number + " (" + pin.net_name + ") in " + conn.id + ".";
                violations.push_back( std::move( v ) );
            }
        }
    }

    return violations;
}

bool SwapConnectionPins( MB_SCHEMATIC& aSchematic, const std::string& aConnectionId, size_t aRowA,
                         size_t aRowB )
{
    MB_CONNECTION* conn = aSchematic.FindConnection( aConnectionId );
    if( !conn || aRowA >= conn->pin_mappings.size() || aRowB >= conn->pin_mappings.size()
        || aRowA == aRowB )
    {
        return false;
    }

    std::swap( conn->pin_mappings[aRowA].to_pin, conn->pin_mappings[aRowB].to_pin );
    std::swap( conn->pin_mappings[aRowA].to_net, conn->pin_mappings[aRowB].to_net );
    conn->pin_mappings[aRowA].swapped = !conn->pin_mappings[aRowA].swapped;
    conn->pin_mappings[aRowB].swapped = !conn->pin_mappings[aRowB].swapped;
    return true;
}

bool ReverseConnectionPinout( MB_SCHEMATIC& aSchematic, const std::string& aConnectionId )
{
    MB_CONNECTION* conn = aSchematic.FindConnection( aConnectionId );
    if( !conn || conn->pin_mappings.size() < 2 )
        return false;

    const size_t n = conn->pin_mappings.size();
    for( size_t i = 0; i < n / 2; ++i )
    {
        std::swap( conn->pin_mappings[i].to_pin, conn->pin_mappings[n - 1 - i].to_pin );
        std::swap( conn->pin_mappings[i].to_net, conn->pin_mappings[n - 1 - i].to_net );
        conn->pin_mappings[i].swapped = true;
        conn->pin_mappings[n - 1 - i].swapped = true;
    }
    return true;
}

std::vector<MB_SYSTEM_NET> BuildSystemNetlist( const MB_SCHEMATIC& aSchematic )
{
    std::map<std::string, MB_SYSTEM_NET> netMap;

    for( const auto& conn : aSchematic.connections )
    {
        for( const auto& pm : conn.pin_mappings )
        {
            std::string sysName = pm.system_net;
            if( sysName.empty() )
                sysName = !pm.from_net.empty() ? pm.from_net : pm.to_net;
            if( sysName.empty() )
                sysName = conn.id + "_PIN_" + pm.from_pin;

            auto& net = netMap[sysName];
            net.name = sysName;
            net.electrical_type = ClassifyNetElectricalType( sysName );
            net.endpoints.push_back( { conn.from_module, conn.from_entry, pm.from_pin, pm.from_net } );
            net.endpoints.push_back( { conn.to_module, conn.to_entry, pm.to_pin, pm.to_net } );
        }
    }

    std::vector<MB_SYSTEM_NET> out;
    out.reserve( netMap.size() );
    for( auto& [k, v] : netMap )
        out.push_back( std::move( v ) );
    return out;
}

std::vector<MB_BOM_ROW> BuildMultiBoardBom( const MB_SCHEMATIC& aSchematic )
{
    std::vector<MB_BOM_ROW> rows;

    for( const auto& mod : aSchematic.modules )
    {
        rows.push_back( { mod.id, mod.id, mod.title.empty() ? mod.id : mod.title, mod.pcb_path,
                          "Board Module", 1 } );

        const auto pcbPath = aSchematic.ResolvePath( mod.pcb_path );
        if( !pcbPath.empty() && std::filesystem::exists( pcbPath ) )
        {
            const MB_PCB_GEOMETRY geom = ExtractPcbGeometry( pcbPath );
            for( const auto& comp : geom.components )
            {
                rows.push_back( { mod.id, comp.reference, comp.value, comp.footprint,
                                  comp.is_connector ? "Connector" : "Component", 1 } );
            }
        }
        else
        {
            for( const auto& entry : mod.entries )
            {
                rows.push_back( { mod.id, entry.reference, entry.value, entry.footprint,
                                  "Connector", 1 } );
            }
        }
    }

    for( const auto& conn : aSchematic.connections )
    {
        if( conn.type != CONN_TYPE::DIRECT )
        {
            std::string desc = ConnTypeToString( conn.type );
            if( conn.cable_length_mm > 0.0 )
                desc += " " + std::to_string( static_cast<int>( conn.cable_length_mm ) ) + "mm";
            if( !conn.wire_gauge.empty() )
                desc += " " + conn.wire_gauge;
            rows.push_back( { "SYSTEM", conn.id, conn.label.empty() ? conn.id : conn.label, desc,
                              "Cable/Harness", 1 } );
        }
    }

    return rows;
}

std::string FormatErcReportJson( const MB_SCHEMATIC&                  aSchematic,
                                 const std::vector<MB_ERC_VIOLATION>& aViolations )
{
    int errors = 0, warnings = 0;
    nlohmann::json vlist = nlohmann::json::array();
    for( const auto& v : aViolations )
    {
        if( v.severity == ERC_SEVERITY::ERROR )
            ++errors;
        else if( v.severity == ERC_SEVERITY::WARNING )
            ++warnings;

        vlist.push_back( { { "severity", ErcSeverityToString( v.severity ) },
                           { "code", ErcCodeToString( v.code ) },
                           { "connection", v.connection_id },
                           { "from_module", v.from_module },
                           { "from_entry", v.from_entry },
                           { "from_pin", v.from_pin },
                           { "to_module", v.to_module },
                           { "to_entry", v.to_entry },
                           { "to_pin", v.to_pin },
                           { "message", v.message } } );
    }

    nlohmann::json root = { { "schema", "kicad_multiboard_erc_v1" },
                            { "title", aSchematic.title },
                            { "modules", aSchematic.modules.size() },
                            { "connections", aSchematic.connections.size() },
                            { "error_count", errors },
                            { "warning_count", warnings },
                            { "violations", vlist } };
    return root.dump( 2 ) + "\n";
}

std::string FormatErcReportText( const MB_SCHEMATIC&                  aSchematic,
                                 const std::vector<MB_ERC_VIOLATION>& aViolations )
{
    std::ostringstream out;
    int                errors = 0, warnings = 0;
    for( const auto& v : aViolations )
    {
        if( v.severity == ERC_SEVERITY::ERROR )
            ++errors;
        else if( v.severity == ERC_SEVERITY::WARNING )
            ++warnings;
    }

    out << "Multi-Board Cross-Board ERC Report: " << aSchematic.title << "\n";
    out << "Modules: " << aSchematic.modules.size()
        << " | Connections: " << aSchematic.connections.size() << " | Errors: " << errors
        << " | Warnings: " << warnings << "\n";
    out << "------------------------------------------------------------------------\n";
    for( const auto& v : aViolations )
    {
        out << "[" << ErcSeverityToString( v.severity ) << "] " << ErcCodeToString( v.code )
            << ": " << v.message << "\n";
    }
    if( aViolations.empty() )
        out << "PASS: 0 cross-board ERC violations.\n";
    return out.str();
}

std::string FormatSystemNetlistJson( const MB_SCHEMATIC&               aSchematic,
                                     const std::vector<MB_SYSTEM_NET>& aNets )
{
    nlohmann::json netsJson = nlohmann::json::array();
    for( const auto& net : aNets )
    {
        nlohmann::json eps = nlohmann::json::array();
        for( const auto& ep : net.endpoints )
        {
            eps.push_back( { { "module", ep.module_id },
                             { "entry", ep.entry_ref },
                             { "pin", ep.pin_number },
                             { "local_net", ep.local_net } } );
        }
        netsJson.push_back( { { "name", net.name },
                              { "type", PinTypeToString( net.electrical_type ) },
                              { "endpoints", eps } } );
    }

    nlohmann::json root = { { "schema", "kicad_multiboard_netlist_v1" },
                            { "title", aSchematic.title },
                            { "net_count", aNets.size() },
                            { "nets", netsJson } };
    return root.dump( 2 ) + "\n";
}

std::string FormatBomCsv( const std::vector<MB_BOM_ROW>& aRows )
{
    std::ostringstream out;
    out << "Module,Reference,Value,Footprint,Category,Quantity\n";
    for( const auto& r : aRows )
    {
        out << CsvEscape( r.module_id ) << "," << CsvEscape( r.reference ) << ","
            << CsvEscape( r.value ) << "," << CsvEscape( r.footprint ) << ","
            << CsvEscape( r.category ) << "," << r.quantity << "\n";
    }
    return out.str();
}

std::string FormatBomJson( const std::vector<MB_BOM_ROW>& aRows )
{
    nlohmann::json arr = nlohmann::json::array();
    for( const auto& r : aRows )
    {
        arr.push_back( { { "module", r.module_id },
                         { "reference", r.reference },
                         { "value", r.value },
                         { "footprint", r.footprint },
                         { "category", r.category },
                         { "quantity", r.quantity } } );
    }
    return nlohmann::json{ { "schema", "kicad_multiboard_bom_v1" }, { "items", arr } }.dump( 2 )
           + "\n";
}

} // namespace MULTIBOARD
