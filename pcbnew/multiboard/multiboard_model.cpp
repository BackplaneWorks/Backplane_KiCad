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

#include "multiboard_model.h"

#include <kiid.h>
#include <sexpr/sexpr.h>
#include <sexpr/sexpr_parser.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <functional>
#include <utility>
#include <map>
#include <numeric>
#include <set>
#include <sstream>


namespace
{
using SX = SEXPR::SEXPR;

std::string quote( const std::string& aText )
{
    std::string out = "\"";

    for( char c : aText )
    {
        if( c == '"' || c == '\\' )
            out += '\\';

        if( c == '\n' )
        {
            out += "\\n";
            continue;
        }

        out += c;
    }

    return out + "\"";
}


std::string num( double aValue )
{
    if( std::abs( aValue ) < 5e-7 )
        aValue = 0.0;

    char buf[64];
    snprintf( buf, sizeof( buf ), "%.6f", aValue );
    std::string s = buf;

    // Trim trailing zeros the way KiCad's own formatter does
    while( !s.empty() && s.back() == '0' )
        s.pop_back();

    if( !s.empty() && s.back() == '.' )
        s.pop_back();

    return s.empty() ? "0" : s;
}


std::string atomText( const SX* aNode )
{
    if( !aNode )
        return {};

    if( aNode->IsString() )
    {
        // SEXPR keeps escapes verbatim; undo the ones quote() writes.
        const std::string& raw = aNode->GetString();
        std::string        out;

        for( size_t i = 0; i < raw.size(); ++i )
        {
            if( raw[i] == '\\' && i + 1 < raw.size() )
            {
                ++i;
                out += raw[i] == 'n' ? '\n' : raw[i];
            }
            else
            {
                out += raw[i];
            }
        }

        return out;
    }

    if( aNode->IsSymbol() )
        return aNode->GetSymbol();

    if( aNode->IsInteger() )
        return std::to_string( aNode->GetLongInteger() );

    if( aNode->IsDouble() )
        return num( aNode->GetDouble() );

    throw MULTIBOARD_PARSE_ERROR( "expected an atom on line " + std::to_string( aNode->GetLineNumber() ) );
}


double atomNumber( const SX* aNode )
{
    if( aNode && aNode->IsInteger() )
        return static_cast<double>( aNode->GetLongInteger() );

    if( aNode && aNode->IsDouble() )
        return aNode->GetDouble();

    throw MULTIBOARD_PARSE_ERROR( "expected a number"
                                  + ( aNode ? " on line " + std::to_string( aNode->GetLineNumber() )
                                            : std::string() ) );
}


bool atomBool( const SX* aNode )
{
    const std::string t = atomText( aNode );

    if( t == "yes" || t == "true" )
        return true;

    if( t == "no" || t == "false" )
        return false;

    throw MULTIBOARD_PARSE_ERROR( "expected yes or no, got '" + t + "'" );
}


/// Head symbol of a list node, or "" for atoms and empty lists.
std::string head( const SX* aNode )
{
    if( !aNode || !aNode->IsList() || aNode->GetNumberOfChildren() == 0 )
        return {};

    const SX* first = aNode->GetChild( 0 );
    return first->IsSymbol() ? first->GetSymbol() : std::string();
}


const SX* arg( const SX* aList, size_t aIndex )
{
    if( aIndex >= aList->GetNumberOfChildren() )
    {
        throw MULTIBOARD_PARSE_ERROR( "(" + head( aList ) + ") is missing a value on line "
                                      + std::to_string( aList->GetLineNumber() ) );
    }

    return aList->GetChild( aIndex );
}


std::unique_ptr<SX> parseRoot( const std::string& aText, const std::string& aRootToken )
{
    // SEXPR::PARSER accepts a truncated file; refuse unbalanced parentheses first.
    int  depth = 0;
    bool inString = false;

    for( size_t i = 0; i < aText.size(); ++i )
    {
        const char c = aText[i];

        if( inString )
        {
            if( c == '\\' )
                ++i;
            else if( c == '"' )
                inString = false;
        }
        else if( c == '"' )
        {
            inString = true;
        }
        else if( c == '(' )
        {
            depth++;
        }
        else if( c == ')' && --depth < 0 )
        {
            break;
        }
    }

    if( depth != 0 || inString )
        throw MULTIBOARD_PARSE_ERROR( "unbalanced parentheses or unterminated string" );

    SEXPR::PARSER          parser;
    std::unique_ptr<SX> root;

    try
    {
        root = parser.Parse( aText );
    }
    catch( const std::exception& e )
    {
        throw MULTIBOARD_PARSE_ERROR( std::string( "malformed S-expression: " ) + e.what() );
    }

    if( !root || head( root.get() ) != aRootToken )
        throw MULTIBOARD_PARSE_ERROR( "not a " + aRootToken + " file" );

    return root;
}


std::string readFile( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath, std::ios::binary );

    if( !in )
        throw MULTIBOARD_PARSE_ERROR( "cannot open " + aPath.string() );

    std::stringstream ss;
    ss << in.rdbuf();
    return ss.str();
}


/// Write via a temporary file and rename so a failed save never truncates the design.
void writeFileAtomic( const std::filesystem::path& aPath, const std::string& aText )
{
    const std::filesystem::path tmp = aPath.string() + ".tmp";

    {
        std::ofstream out( tmp, std::ios::binary | std::ios::trunc );

        if( !out )
            throw std::runtime_error( "cannot write " + tmp.string() );

        out << aText;
        out.close();

        if( !out )
            throw std::runtime_error( "cannot finish writing " + tmp.string() );
    }

    std::error_code ec;
    std::filesystem::rename( tmp, aPath, ec );

    if( ec )
    {
        std::filesystem::remove( tmp, ec );
        throw std::runtime_error( "cannot replace " + aPath.string() );
    }
}


std::string upper( std::string aText )
{
    std::transform( aText.begin(), aText.end(), aText.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
    return aText;
}


/// Strip KiCad's hierarchical path prefix ("/sheet/SDA" -> "SDA").
std::string leafName( const std::string& aNet )
{
    const size_t slash = aNet.find_last_of( '/' );
    return slash == std::string::npos ? aNet : aNet.substr( slash + 1 );
}
} // namespace


// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

bool MbPinLess( const std::string& aA, const std::string& aB )
{
    size_t i = 0, j = 0;

    while( i < aA.size() && j < aB.size() )
    {
        if( std::isdigit( (unsigned char) aA[i] ) && std::isdigit( (unsigned char) aB[j] ) )
        {
            size_t ie = i, je = j;

            while( ie < aA.size() && std::isdigit( (unsigned char) aA[ie] ) )
                ++ie;

            while( je < aB.size() && std::isdigit( (unsigned char) aB[je] ) )
                ++je;

            const unsigned long long na = std::stoull( aA.substr( i, std::min<size_t>( ie - i, 18 ) ) );
            const unsigned long long nb = std::stoull( aB.substr( j, std::min<size_t>( je - j, 18 ) ) );

            if( na != nb )
                return na < nb;

            i = ie;
            j = je;
            continue;
        }

        if( aA[i] != aB[j] )
            return aA[i] < aB[j];

        ++i;
        ++j;
    }

    return ( aA.size() - i ) < ( aB.size() - j );
}


bool MbIsAutoNet( const std::string& aNet )
{
    const std::string leaf = leafName( aNet );
    return leaf.rfind( "Net-(", 0 ) == 0 || leaf.rfind( "unconnected-(", 0 ) == 0;
}


bool MbIsGroundNet( const std::string& aNet )
{
    const std::string n = upper( leafName( aNet ) );

    if( n.empty() )
        return false;

    static const std::set<std::string> exact = { "GND", "AGND", "DGND", "PGND", "SGND", "GNDA",
                                                 "GNDD", "GNDPWR", "GNDREF", "VSS", "VSSA",
                                                 "0V", "EARTH", "CHASSIS" };

    return exact.count( n ) || n.rfind( "GND_", 0 ) == 0 || n.rfind( "GND", 0 ) == 0;
}


bool MbIsPowerNet( const std::string& aNet )
{
    const std::string n = upper( leafName( aNet ) );

    if( n.empty() || MbIsGroundNet( n ) || MbIsAutoNet( aNet ) )
        return false;

    // +5V, +3V3, -12V, +VBAT ...
    if( n[0] == '+' || ( n[0] == '-' && n.size() > 1 && std::isdigit( (unsigned char) n[1] ) ) )
        return true;

    static const char* prefixes[] = { "VCC", "VDD", "VBUS", "VBAT", "VIN", "VSYS", "VMOT", "VPP",
                                      "VAA", "VLED", "PWR_", "V+" };

    for( const char* p : prefixes )
    {
        if( n.rfind( p, 0 ) == 0 )
            return true;
    }

    // 3V3, 5V, 12V, 1V8
    if( std::isdigit( (unsigned char) n[0] ) )
    {
        size_t k = 0;

        while( k < n.size() && std::isdigit( (unsigned char) n[k] ) )
            ++k;

        if( k < n.size() && n[k] == 'V' )
        {
            const std::string rest = n.substr( k + 1 );
            return rest.empty() || std::all_of( rest.begin(), rest.end(),
                                                []( unsigned char c ) { return std::isdigit( c ); } );
        }
    }

    return false;
}


std::string MbNewUuid()
{
    return KIID().AsStdString();
}


// ---------------------------------------------------------------------------------------------
// Entries, modules and connections
// ---------------------------------------------------------------------------------------------

const MB_PIN* MB_ENTRY::FindPin( const std::string& aNumber ) const
{
    for( const MB_PIN& pin : pins )
    {
        if( pin.number == aNumber )
            return &pin;
    }

    return nullptr;
}


const MB_ENTRY* MB_MODULE::FindEntry( const std::string& aRef ) const
{
    for( const MB_ENTRY& entry : entries )
    {
        if( entry.ref == aRef )
            return &entry;
    }

    return nullptr;
}


MB_ENTRY* MB_MODULE::FindEntry( const std::string& aRef )
{
    return const_cast<MB_ENTRY*>( std::as_const( *this ).FindEntry( aRef ) );
}


std::filesystem::path MB_MODULE::ProjectPath( const std::filesystem::path& aBase ) const
{
    std::filesystem::path p( project );
    return ( p.is_absolute() ? p : aBase / p ).lexically_normal();
}


std::filesystem::path MB_MODULE::PcbPath( const std::filesystem::path& aBase ) const
{
    return ProjectPath( aBase ).replace_extension( ".kicad_pcb" );
}


std::filesystem::path MB_MODULE::SchematicPath( const std::filesystem::path& aBase ) const
{
    return ProjectPath( aBase ).replace_extension( ".kicad_sch" );
}


double MB_MODULE::HeightMm() const
{
    // Title band + one row per entry; at least room for two rows.
    return 12.0 + 7.62 * std::max<size_t>( entries.size(), 2 );
}


std::string MbConnectionTypeToken( MB_CONNECTION_TYPE aType )
{
    switch( aType )
    {
    case MB_CONNECTION_TYPE::DIRECT:  return "direct";
    case MB_CONNECTION_TYPE::WIRE:    return "wire";
    case MB_CONNECTION_TYPE::CABLE:   return "cable";
    case MB_CONNECTION_TYPE::HARNESS: return "harness";
    }

    return "direct";
}


std::string MbConnectionTypeLabel( MB_CONNECTION_TYPE aType )
{
    switch( aType )
    {
    case MB_CONNECTION_TYPE::DIRECT:  return "Direct";
    case MB_CONNECTION_TYPE::WIRE:    return "Wire";
    case MB_CONNECTION_TYPE::CABLE:   return "Cable";
    case MB_CONNECTION_TYPE::HARNESS: return "Harness";
    }

    return "Direct";
}


std::optional<MB_CONNECTION_TYPE> MbConnectionTypeFromToken( const std::string& aToken )
{
    for( MB_CONNECTION_TYPE t : { MB_CONNECTION_TYPE::DIRECT, MB_CONNECTION_TYPE::WIRE,
                                  MB_CONNECTION_TYPE::CABLE, MB_CONNECTION_TYPE::HARNESS } )
    {
        if( MbConnectionTypeToken( t ) == aToken )
            return t;
    }

    return std::nullopt;
}


std::vector<MB_PIN_LINK> MB_CONNECTION::EffectivePins( const MB_ENTRY* aFrom ) const
{
    if( !pins.empty() || !aFrom )
        return pins;

    std::vector<MB_PIN_LINK> identity;

    for( const MB_PIN& pin : aFrom->pins )
        identity.push_back( { pin.number, pin.number } );

    return identity;
}


bool MB_CONNECTION::SwapToPins( const MB_ENTRY* aFrom, const std::string& aToA,
                                const std::string& aToB )
{
    if( aToA == aToB )
        return false;

    if( pins.empty() )
        pins = EffectivePins( aFrom );

    MB_PIN_LINK* a = nullptr;
    MB_PIN_LINK* b = nullptr;

    for( MB_PIN_LINK& link : pins )
    {
        if( link.to_pin == aToA )
            a = &link;
        else if( link.to_pin == aToB )
            b = &link;
    }

    if( !a || !b )
        return false;

    std::swap( a->to_pin, b->to_pin );
    return true;
}


// ---------------------------------------------------------------------------------------------
// MB_SYSTEM
// ---------------------------------------------------------------------------------------------

const MB_MODULE* MB_SYSTEM::FindModule( const std::string& aName ) const
{
    for( const MB_MODULE& module : modules )
    {
        if( module.name == aName )
            return &module;
    }

    return nullptr;
}


MB_MODULE* MB_SYSTEM::FindModule( const std::string& aName )
{
    return const_cast<MB_MODULE*>( std::as_const( *this ).FindModule( aName ) );
}


MB_CONNECTION* MB_SYSTEM::FindConnection( const std::string& aUuid )
{
    for( MB_CONNECTION& c : connections )
    {
        if( c.uuid == aUuid )
            return &c;
    }

    return nullptr;
}


const MB_ENTRY* MB_SYSTEM::FindEntry( const std::string& aModule, const std::string& aRef ) const
{
    const MB_MODULE* module = FindModule( aModule );
    return module ? module->FindEntry( aRef ) : nullptr;
}


std::string MB_SYSTEM::Format() const
{
    std::ostringstream o;

    o << "(kicad_mbsch\n";
    o << "\t(version " << version << ")\n";
    o << "\t(generator \"kicad\")\n";
    o << "\t(name " << quote( name ) << ")\n";

    for( const MB_MODULE& m : modules )
    {
        o << "\t(module\n";
        o << "\t\t(uuid " << quote( m.uuid ) << ")\n";
        o << "\t\t(name " << quote( m.name ) << ")\n";
        o << "\t\t(project " << quote( m.project ) << ")\n";
        o << "\t\t(at " << num( m.x_mm ) << " " << num( m.y_mm ) << ")\n";
        o << "\t\t(width " << num( m.width_mm ) << ")\n";

        for( const MB_ENTRY& e : m.entries )
        {
            o << "\t\t(entry\n";
            o << "\t\t\t(ref " << quote( e.ref ) << ")\n";
            o << "\t\t\t(footprint " << quote( e.footprint ) << ")\n";
            o << "\t\t\t(value " << quote( e.value ) << ")\n";
            o << "\t\t\t(side " << ( e.bottom ? "bottom" : "top" ) << ")\n";
            o << "\t\t\t(at " << num( e.x_mm ) << " " << num( e.y_mm ) << " "
              << num( e.rotation_deg ) << ")\n";

            for( const MB_PIN& p : e.pins )
                o << "\t\t\t(pin " << quote( p.number ) << " " << quote( p.net ) << ")\n";

            o << "\t\t)\n";
        }

        o << "\t)\n";
    }

    for( const MB_CONNECTION& c : connections )
    {
        o << "\t(connection\n";
        o << "\t\t(uuid " << quote( c.uuid ) << ")\n";
        o << "\t\t(type " << MbConnectionTypeToken( c.type ) << ")\n";
        o << "\t\t(from " << quote( c.from_module ) << " " << quote( c.from_entry ) << ")\n";
        o << "\t\t(to " << quote( c.to_module ) << " " << quote( c.to_entry ) << ")\n";

        if( !c.harness.empty() )
            o << "\t\t(harness " << quote( c.harness ) << ")\n";

        if( c.length_mm > 0.0 )
            o << "\t\t(length " << num( c.length_mm ) << ")\n";

        for( const MB_PIN_LINK& link : c.pins )
            o << "\t\t(map " << quote( link.from_pin ) << " " << quote( link.to_pin ) << ")\n";

        o << "\t)\n";
    }

    o << ")\n";
    return o.str();
}


MB_SYSTEM MB_SYSTEM::Parse( const std::string& aText )
{
    std::unique_ptr<SX> root = parseRoot( aText, "kicad_mbsch" );
    MB_SYSTEM              sys;
    std::set<std::string>  moduleNames;

    for( size_t i = 1; i < root->GetNumberOfChildren(); ++i )
    {
        const SX*      node = root->GetChild( i );
        const std::string token = head( node );

        if( token == "version" )
        {
            sys.version = static_cast<int>( atomNumber( arg( node, 1 ) ) );

            if( sys.version > MULTIBOARD_FILE_VERSION )
                throw MULTIBOARD_PARSE_ERROR( "file was written by a newer KiCad (version "
                                              + std::to_string( sys.version ) + ")" );
        }
        else if( token == "name" )
        {
            sys.name = atomText( arg( node, 1 ) );
        }
        else if( token == "module" )
        {
            MB_MODULE m;

            for( size_t k = 1; k < node->GetNumberOfChildren(); ++k )
            {
                const SX*      f = node->GetChild( k );
                const std::string ft = head( f );

                if( ft == "uuid" )
                    m.uuid = atomText( arg( f, 1 ) );
                else if( ft == "name" )
                    m.name = atomText( arg( f, 1 ) );
                else if( ft == "project" )
                    m.project = atomText( arg( f, 1 ) );
                else if( ft == "at" )
                {
                    m.x_mm = atomNumber( arg( f, 1 ) );
                    m.y_mm = atomNumber( arg( f, 2 ) );
                }
                else if( ft == "width" )
                    m.width_mm = atomNumber( arg( f, 1 ) );
                else if( ft == "entry" )
                {
                    MB_ENTRY e;

                    for( size_t q = 1; q < f->GetNumberOfChildren(); ++q )
                    {
                        const SX*      g = f->GetChild( q );
                        const std::string gt = head( g );

                        if( gt == "ref" )
                            e.ref = atomText( arg( g, 1 ) );
                        else if( gt == "footprint" )
                            e.footprint = atomText( arg( g, 1 ) );
                        else if( gt == "value" )
                            e.value = atomText( arg( g, 1 ) );
                        else if( gt == "side" )
                            e.bottom = atomText( arg( g, 1 ) ) == "bottom";
                        else if( gt == "at" )
                        {
                            e.x_mm = atomNumber( arg( g, 1 ) );
                            e.y_mm = atomNumber( arg( g, 2 ) );

                            if( g->GetNumberOfChildren() > 3 )
                                e.rotation_deg = atomNumber( g->GetChild( 3 ) );
                        }
                        else if( gt == "pin" )
                        {
                            e.pins.push_back( { atomText( arg( g, 1 ) ),
                                                g->GetNumberOfChildren() > 2
                                                        ? atomText( g->GetChild( 2 ) )
                                                        : std::string() } );
                        }
                    }

                    if( e.ref.empty() )
                        throw MULTIBOARD_PARSE_ERROR( "board entry without a ref in module " + m.name );

                    m.entries.push_back( std::move( e ) );
                }
            }

            if( m.name.empty() )
                throw MULTIBOARD_PARSE_ERROR( "board module without a name" );

            if( !moduleNames.insert( m.name ).second )
                throw MULTIBOARD_PARSE_ERROR( "duplicate board module name " + m.name );

            if( m.uuid.empty() )
                m.uuid = MbNewUuid();

            sys.modules.push_back( std::move( m ) );
        }
        else if( token == "connection" )
        {
            MB_CONNECTION c;

            for( size_t k = 1; k < node->GetNumberOfChildren(); ++k )
            {
                const SX*      f = node->GetChild( k );
                const std::string ft = head( f );

                if( ft == "uuid" )
                    c.uuid = atomText( arg( f, 1 ) );
                else if( ft == "type" )
                {
                    const std::string t = atomText( arg( f, 1 ) );
                    auto              type = MbConnectionTypeFromToken( t );

                    if( !type )
                        throw MULTIBOARD_PARSE_ERROR( "unknown connection type '" + t + "'" );

                    c.type = *type;
                }
                else if( ft == "from" )
                {
                    c.from_module = atomText( arg( f, 1 ) );
                    c.from_entry = atomText( arg( f, 2 ) );
                }
                else if( ft == "to" )
                {
                    c.to_module = atomText( arg( f, 1 ) );
                    c.to_entry = atomText( arg( f, 2 ) );
                }
                else if( ft == "harness" )
                    c.harness = atomText( arg( f, 1 ) );
                else if( ft == "length" )
                    c.length_mm = atomNumber( arg( f, 1 ) );
                else if( ft == "map" )
                    c.pins.push_back( { atomText( arg( f, 1 ) ), atomText( arg( f, 2 ) ) } );
            }

            if( c.from_module.empty() || c.to_module.empty() )
                throw MULTIBOARD_PARSE_ERROR( "connection without both ends" );

            if( c.uuid.empty() )
                c.uuid = MbNewUuid();

            sys.connections.push_back( std::move( c ) );
        }
        // Unknown top-level tokens are ignored for forward compatibility.
    }

    return sys;
}


MB_SYSTEM MB_SYSTEM::Load( const std::filesystem::path& aPath )
{
    MB_SYSTEM sys = Parse( readFile( aPath ) );
    sys.base_directory = std::filesystem::absolute( aPath ).parent_path();
    return sys;
}


void MB_SYSTEM::Save( const std::filesystem::path& aPath ) const
{
    writeFileAtomic( aPath, Format() );
}


// ---------------------------------------------------------------------------------------------
// Net propagation
// ---------------------------------------------------------------------------------------------

std::vector<MB_SYSTEM_NET> MbPropagateNets( const MB_SYSTEM& aSystem )
{
    // Union-find over (module, child net) nodes.  Pins without a net get their own node so a
    // mapped-but-unconnected pin still shows up as a single-member system net.
    std::map<std::string, std::string> parent;

    auto key = []( const std::string& aModule, const std::string& aNet )
    {
        return aModule + '\x1f' + aNet;
    };

    std::function<std::string( const std::string& )> find = [&]( const std::string& k )
    {
        auto it = parent.find( k );

        if( it == parent.end() )
        {
            parent[k] = k;
            return k;
        }

        if( it->second == k )
            return k;

        std::string root = find( it->second );
        parent[k] = root;
        return root;
    };

    auto unite = [&]( const std::string& a, const std::string& b )
    {
        std::string ra = find( a ), rb = find( b );

        if( ra != rb )
            parent[ra] = rb;
    };

    std::map<std::string, std::set<std::string>> pinsOfNode;

    for( const MB_CONNECTION& c : aSystem.connections )
    {
        const MB_ENTRY* from = aSystem.FindEntry( c.from_module, c.from_entry );
        const MB_ENTRY* to = aSystem.FindEntry( c.to_module, c.to_entry );

        if( !from || !to )
            continue;

        for( const MB_PIN_LINK& link : c.EffectivePins( from ) )
        {
            const MB_PIN* a = from->FindPin( link.from_pin );
            const MB_PIN* b = to->FindPin( link.to_pin );

            if( !a || !b )
                continue;

            const std::string ka = key( c.from_module,
                                        a->net.empty() ? "?" + from->ref + "." + a->number : a->net );
            const std::string kb = key( c.to_module,
                                        b->net.empty() ? "?" + to->ref + "." + b->number : b->net );
            find( ka );
            find( kb );
            unite( ka, kb );
            pinsOfNode[ka].insert( c.from_module + "." + from->ref + "." + a->number );
            pinsOfNode[kb].insert( c.to_module + "." + to->ref + "." + b->number );
        }
    }

    std::map<std::string, MB_SYSTEM_NET> groups;

    for( const auto& [k, unused] : parent )
    {
        const std::string root = find( k );
        const size_t      sep = k.find( '\x1f' );
        MB_SYSTEM_NET&    net = groups[root];

        net.board_nets.emplace_back( k.substr( 0, sep ), k.substr( sep + 1 ) );

        for( const std::string& p : pinsOfNode[k] )
            net.pins.push_back( p );
    }

    std::vector<MB_SYSTEM_NET> result;

    for( auto& [root, net] : groups )
    {
        std::sort( net.board_nets.begin(), net.board_nets.end() );
        std::sort( net.pins.begin(), net.pins.end() );

        // Name: prefer a power/ground name, then any user name, then the first auto name.
        std::string best;
        int         bestRank = 99;

        for( const auto& [module, child] : net.board_nets )
        {
            if( child.empty() || child[0] == '?' )
                continue;

            const std::string leaf = leafName( child );
            int rank = MbIsGroundNet( leaf ) || MbIsPowerNet( leaf ) ? 0 : MbIsAutoNet( child ) ? 2 : 1;

            if( rank < bestRank || ( rank == bestRank && leaf < best ) )
            {
                best = leaf;
                bestRank = rank;
            }
        }

        net.name = best.empty() ? "unconnected-(" + net.pins.front() + ")" : best;
        result.push_back( std::move( net ) );
    }

    std::sort( result.begin(), result.end(),
               []( const MB_SYSTEM_NET& a, const MB_SYSTEM_NET& b ) { return a.name < b.name; } );
    return result;
}


// ---------------------------------------------------------------------------------------------
// MB_ASSEMBLY
// ---------------------------------------------------------------------------------------------

MB_PLACEMENT* MB_ASSEMBLY::FindPlacement( const std::string& aModule )
{
    return const_cast<MB_PLACEMENT*>( std::as_const( *this ).FindPlacement( aModule ) );
}


const MB_PLACEMENT* MB_ASSEMBLY::FindPlacement( const std::string& aModule ) const
{
    for( const MB_PLACEMENT& p : boards )
    {
        if( p.module == aModule )
            return &p;
    }

    return nullptr;
}


const MB_MATE* MB_ASSEMBLY::MateForMoving( const std::string& aModule ) const
{
    for( const MB_MATE& m : mates )
    {
        if( m.moving_module == aModule )
            return &m;
    }

    return nullptr;
}


MB_MATE* MB_ASSEMBLY::MateForMoving( const std::string& aModule )
{
    return const_cast<MB_MATE*>( std::as_const( *this ).MateForMoving( aModule ) );
}


std::filesystem::path MB_ASSEMBLY::SystemPath() const
{
    std::filesystem::path p( system );
    return ( p.is_absolute() ? p : base_directory / p ).lexically_normal();
}


std::string MB_ASSEMBLY::Format() const
{
    std::ostringstream o;

    o << "(kicad_mbasm\n";
    o << "\t(version " << MULTIBOARD_FILE_VERSION << ")\n";
    o << "\t(generator \"kicad\")\n";
    o << "\t(system " << quote( system ) << ")\n";
    o << "\t(min_board_clearance " << num( min_board_clearance_mm ) << ")\n";

    for( const MB_PLACEMENT& p : boards )
    {
        o << "\t(board\n";
        o << "\t\t(module " << quote( p.module ) << ")\n";
        o << "\t\t(at " << num( p.translation[0] ) << " " << num( p.translation[1] ) << " "
          << num( p.translation[2] ) << ")\n";
        o << "\t\t(rotate " << num( p.rotation[0] ) << " " << num( p.rotation[1] ) << " "
          << num( p.rotation[2] ) << ")\n";
        o << "\t\t(visible " << ( p.visible ? "yes" : "no" ) << ")\n";
        o << "\t)\n";
    }

    for( const MB_MATE& m : mates )
    {
        o << "\t(mate\n";
        o << "\t\t(uuid " << quote( m.uuid ) << ")\n";
        o << "\t\t(fixed " << quote( m.fixed_module ) << " " << quote( m.fixed_entry ) << ")\n";
        o << "\t\t(moving " << quote( m.moving_module ) << " " << quote( m.moving_entry ) << ")\n";
        o << "\t\t(standoff " << num( m.standoff_mm ) << ")\n";
        o << "\t\t(offset " << num( m.offset_x_mm ) << " " << num( m.offset_y_mm ) << ")\n";
        o << "\t\t(rotate " << num( m.rotate_deg ) << ")\n";
        o << "\t\t(flip " << ( m.flip ? "yes" : "no" ) << ")\n";
        o << "\t)\n";
    }

    o << ")\n";
    return o.str();
}


MB_ASSEMBLY MB_ASSEMBLY::Parse( const std::string& aText )
{
    std::unique_ptr<SX> root = parseRoot( aText, "kicad_mbasm" );
    MB_ASSEMBLY            a;

    for( size_t i = 1; i < root->GetNumberOfChildren(); ++i )
    {
        const SX*      node = root->GetChild( i );
        const std::string token = head( node );

        if( token == "version" )
        {
            if( atomNumber( arg( node, 1 ) ) > MULTIBOARD_FILE_VERSION )
                throw MULTIBOARD_PARSE_ERROR( "file was written by a newer KiCad" );
        }
        else if( token == "system" )
        {
            a.system = atomText( arg( node, 1 ) );
        }
        else if( token == "min_board_clearance" )
        {
            a.min_board_clearance_mm = atomNumber( arg( node, 1 ) );
        }
        else if( token == "board" )
        {
            MB_PLACEMENT p;

            for( size_t k = 1; k < node->GetNumberOfChildren(); ++k )
            {
                const SX*      f = node->GetChild( k );
                const std::string ft = head( f );

                if( ft == "module" )
                    p.module = atomText( arg( f, 1 ) );
                else if( ft == "at" )
                    for( size_t q = 0; q < 3; ++q )
                        p.translation[q] = atomNumber( arg( f, q + 1 ) );
                else if( ft == "rotate" )
                    for( size_t q = 0; q < 3; ++q )
                        p.rotation[q] = atomNumber( arg( f, q + 1 ) );
                else if( ft == "visible" )
                    p.visible = atomBool( arg( f, 1 ) );
            }

            if( p.module.empty() )
                throw MULTIBOARD_PARSE_ERROR( "assembly board without a module" );

            a.boards.push_back( p );
        }
        else if( token == "mate" )
        {
            MB_MATE m;

            for( size_t k = 1; k < node->GetNumberOfChildren(); ++k )
            {
                const SX*      f = node->GetChild( k );
                const std::string ft = head( f );

                if( ft == "uuid" )
                    m.uuid = atomText( arg( f, 1 ) );
                else if( ft == "fixed" )
                {
                    m.fixed_module = atomText( arg( f, 1 ) );
                    m.fixed_entry = atomText( arg( f, 2 ) );
                }
                else if( ft == "moving" )
                {
                    m.moving_module = atomText( arg( f, 1 ) );
                    m.moving_entry = atomText( arg( f, 2 ) );
                }
                else if( ft == "standoff" )
                    m.standoff_mm = atomNumber( arg( f, 1 ) );
                else if( ft == "offset" )
                {
                    m.offset_x_mm = atomNumber( arg( f, 1 ) );
                    m.offset_y_mm = atomNumber( arg( f, 2 ) );
                }
                else if( ft == "rotate" )
                    m.rotate_deg = atomNumber( arg( f, 1 ) );
                else if( ft == "flip" )
                    m.flip = atomBool( arg( f, 1 ) );
            }

            if( m.fixed_module.empty() || m.moving_module.empty() )
                throw MULTIBOARD_PARSE_ERROR( "mate without fixed and moving connectors" );

            if( m.fixed_module == m.moving_module )
                throw MULTIBOARD_PARSE_ERROR( "mate cannot join a board to itself" );

            if( a.MateForMoving( m.moving_module ) )
                throw MULTIBOARD_PARSE_ERROR( "board " + m.moving_module
                                              + " is the moving side of more than one mate" );

            if( m.uuid.empty() )
                m.uuid = MbNewUuid();

            a.mates.push_back( m );
        }
    }

    return a;
}


MB_ASSEMBLY MB_ASSEMBLY::Load( const std::filesystem::path& aPath )
{
    MB_ASSEMBLY a = Parse( readFile( aPath ) );
    a.base_directory = std::filesystem::absolute( aPath ).parent_path();
    return a;
}


void MB_ASSEMBLY::Save( const std::filesystem::path& aPath ) const
{
    writeFileAtomic( aPath, Format() );
}
