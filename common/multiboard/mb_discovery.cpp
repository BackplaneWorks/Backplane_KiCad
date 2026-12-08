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

#include <multiboard/mb_discovery.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iomanip>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>

namespace MULTIBOARD
{

namespace
{

struct NODE
{
    bool              is_list = false;
    std::string       atom;
    std::vector<NODE> children;

    const NODE* Find( const std::string& aKey ) const
    {
        for( const auto& c : children )
        {
            if( c.is_list && !c.children.empty() && !c.children[0].is_list
                && c.children[0].atom == aKey )
            {
                return &c;
            }
        }
        return nullptr;
    }

    std::string Str( size_t aIdx, const std::string& aDef = "" ) const
    {
        if( aIdx < children.size() && !children[aIdx].is_list )
            return children[aIdx].atom;
        return aDef;
    }

    double Dbl( size_t aIdx, double aDef = 0.0 ) const
    {
        if( aIdx < children.size() && !children[aIdx].is_list )
        {
            try
            {
                return std::stod( children[aIdx].atom );
            }
            catch( ... )
            {
            }
        }
        return aDef;
    }
};

class PARSER
{
public:
    explicit PARSER( const std::string& aText ) : m_s( aText ) {}

    NODE Parse()
    {
        Skip();
        if( m_i >= m_s.size() || m_s[m_i] != '(' )
            throw std::runtime_error( "Invalid S-expression file" );
        return ParseNode();
    }

private:
    void Skip()
    {
        while( m_i < m_s.size() )
        {
            char c = m_s[m_i];
            if( std::isspace( static_cast<unsigned char>( c ) ) )
                ++m_i;
            else if( c == '#' )
                while( m_i < m_s.size() && m_s[m_i] != '\n' )
                    ++m_i;
            else
                break;
        }
    }

    NODE ParseNode()
    {
        Skip();
        if( m_i >= m_s.size() )
            throw std::runtime_error( "Unexpected EOF in S-expression" );

        if( m_s[m_i] == '(' )
        {
            ++m_i;
            NODE n;
            n.is_list = true;
            while( true )
            {
                Skip();
                if( m_i >= m_s.size() )
                    throw std::runtime_error( "Unterminated list in S-expression" );
                if( m_s[m_i] == ')' )
                {
                    ++m_i;
                    break;
                }
                n.children.push_back( ParseNode() );
            }
            return n;
        }

        if( m_s[m_i] == '"' )
        {
            ++m_i;
            std::string val;
            while( m_i < m_s.size() && m_s[m_i] != '"' )
            {
                if( m_s[m_i] == '\\' && m_i + 1 < m_s.size() )
                {
                    ++m_i;
                    char e = m_s[m_i++];
                    val.push_back( e == 'n' ? '\n' : e );
                }
                else
                {
                    val.push_back( m_s[m_i++] );
                }
            }
            if( m_i < m_s.size() )
                ++m_i;
            NODE n;
            n.atom = std::move( val );
            return n;
        }

        size_t start = m_i;
        while( m_i < m_s.size() && !std::isspace( static_cast<unsigned char>( m_s[m_i] ) )
               && m_s[m_i] != '(' && m_s[m_i] != ')' )
        {
            ++m_i;
        }
        NODE n;
        n.atom = m_s.substr( start, m_i - start );
        return n;
    }

    const std::string& m_s;
    size_t             m_i = 0;
};

std::string ReadFileText( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath, std::ios::binary );
    if( !in )
        return {};
    std::ostringstream oss;
    oss << in.rdbuf();
    return oss.str();
}

std::string ToUpper( std::string aStr )
{
    std::transform( aStr.begin(), aStr.end(), aStr.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
    return aStr;
}

bool IsConnectorFootprint( const std::string& aRef, const std::string& aValue,
                           const std::string& aFootprint, bool aHasMbProp )
{
    if( aHasMbProp )
        return true;

    const std::string r = ToUpper( aRef );
    if( !r.empty() )
    {
        if( ( r[0] == 'J' || r[0] == 'P' || r[0] == 'X' ) && r.size() >= 2
            && std::isdigit( static_cast<unsigned char>( r[1] ) ) )
        {
            return true;
        }
        if( r.rfind( "CN", 0 ) == 0 || r.rfind( "CON", 0 ) == 0 )
            return true;
    }

    const std::string fp = ToUpper( aFootprint );
    const std::string val = ToUpper( aValue );
    for( const char* kw : { "CONNECTOR", "PINHEADER", "PINSOCKET", "HEADER", "MEZZ", "CONN_" } )
    {
        if( fp.find( kw ) != std::string::npos || val.find( kw ) != std::string::npos )
            return true;
    }
    return false;
}

bool NaturalPinLess( const std::string& aA, const std::string& aB )
{
    try
    {
        size_t pa = 0, pb = 0;
        int    ia = std::stoi( aA, &pa );
        int    ib = std::stoi( aB, &pb );
        if( pa == aA.size() && pb == aB.size() )
            return ia < ib;
    }
    catch( ... )
    {
    }
    return aA < aB;
}

std::string MakeRelPath( const std::filesystem::path& aPath, const std::filesystem::path& aBase )
{
    if( aPath.empty() )
        return {};
    if( aBase.empty() )
        return aPath.string();
    std::error_code ec;
    auto            rel = std::filesystem::relative( aPath, aBase, ec );
    if( !ec && !rel.empty() )
        return rel.generic_string();
    return aPath.generic_string();
}

} // namespace

std::string ComputeChildSourceHash( const std::filesystem::path& aPcbPath,
                                    const std::filesystem::path& aSchPath )
{
    uint64_t hash = 14695981039346656037ULL;
    auto     mix = [&]( const std::string& data )
    {
        for( unsigned char c : data )
        {
            hash ^= static_cast<uint64_t>( c );
            hash *= 1099511628211ULL;
        }
    };

    if( !aPcbPath.empty() && std::filesystem::exists( aPcbPath ) )
        mix( ReadFileText( aPcbPath ) );
    if( !aSchPath.empty() && std::filesystem::exists( aSchPath ) )
        mix( ReadFileText( aSchPath ) );

    std::ostringstream oss;
    oss << std::hex << std::setfill( '0' ) << std::setw( 16 ) << hash;
    return oss.str();
}

void ResolveChildProjectPaths( const std::filesystem::path& aAnyChildFile,
                               std::filesystem::path&       aOutPro,
                               std::filesystem::path&       aOutSch,
                               std::filesystem::path&       aOutPcb )
{
    const auto abs = std::filesystem::weakly_canonical( aAnyChildFile );
    const auto dir = abs.parent_path();
    const auto stem = abs.stem().string();

    aOutPro = dir / ( stem + ".kicad_pro" );
    aOutSch = dir / ( stem + ".kicad_sch" );
    aOutPcb = dir / ( stem + ".kicad_pcb" );

    if( !std::filesystem::exists( aOutPro ) )
        aOutPro.clear();
    if( !std::filesystem::exists( aOutSch ) )
        aOutSch.clear();
    if( !std::filesystem::exists( aOutPcb ) )
        aOutPcb.clear();

    const std::string ext = abs.extension().string();
    if( ext == ".kicad_pro" )
        aOutPro = abs;
    else if( ext == ".kicad_sch" )
        aOutSch = abs;
    else if( ext == ".kicad_pcb" )
        aOutPcb = abs;
}

MB_PCB_GEOMETRY ExtractPcbGeometry( const std::filesystem::path& aPcbPath )
{
    MB_PCB_GEOMETRY geom;
    const std::string text = ReadFileText( aPcbPath );
    if( text.empty() )
        return geom;

    NODE root = PARSER( text ).Parse();
    if( !root.is_list || root.Str( 0 ) != "kicad_pcb" )
        return geom;

    if( const auto* gen = root.Find( "general" ) )
    {
        if( const auto* th = gen->Find( "thickness" ) )
            geom.thickness_mm = th->Dbl( 1, 1.6 );
    }

    double minX = std::numeric_limits<double>::infinity();
    double minY = std::numeric_limits<double>::infinity();
    double maxX = -std::numeric_limits<double>::infinity();
    double maxY = -std::numeric_limits<double>::infinity();

    auto expand = [&]( double x, double y )
    {
        minX = std::min( minX, x );
        minY = std::min( minY, y );
        maxX = std::max( maxX, x );
        maxY = std::max( maxY, y );
    };

    for( const auto& c : root.children )
    {
        if( !c.is_list || c.children.empty() )
            continue;
        const std::string tag = c.Str( 0 );

        if( tag == "gr_rect" || tag == "gr_line" )
        {
            const auto* layer = c.Find( "layer" );
            if( layer && layer->Str( 1 ) == "Edge.Cuts" )
            {
                if( const auto* st = c.Find( "start" ) )
                    expand( st->Dbl( 1 ), st->Dbl( 2 ) );
                if( const auto* en = c.Find( "end" ) )
                    expand( en->Dbl( 1 ), en->Dbl( 2 ) );
            }
        }
        else if( tag == "gr_poly" )
        {
            const auto* layer = c.Find( "layer" );
            if( layer && layer->Str( 1 ) == "Edge.Cuts" )
            {
                if( const auto* pts = c.Find( "pts" ) )
                {
                    for( const auto& pt : pts->children )
                    {
                        if( pt.is_list && pt.Str( 0 ) == "xy" )
                            expand( pt.Dbl( 1 ), pt.Dbl( 2 ) );
                    }
                }
            }
        }
        else if( tag == "footprint" )
        {
            MB_COMPONENT_3D comp;
            comp.footprint = c.Str( 1 );
            if( const auto* layer = c.Find( "layer" ) )
                comp.side = ( layer->Str( 1 ) == "B.Cu" ) ? "bottom" : "top";
            if( const auto* at = c.Find( "at" ) )
            {
                comp.x_mm = at->Dbl( 1 );
                comp.y_mm = at->Dbl( 2 );
                comp.rot_deg = at->Dbl( 3, 0.0 );
            }

            bool hasMbProp = false;
            double pMinX = 0.0, pMinY = 0.0, pMaxX = 0.0, pMaxY = 0.0;
            bool   hasPads = false;
            int    padCount = 0;

            for( const auto& fc : c.children )
            {
                if( !fc.is_list || fc.children.empty() )
                    continue;
                const std::string ftag = fc.Str( 0 );
                if( ftag == "property" )
                {
                    const std::string pname = fc.Str( 1 );
                    const std::string pval = fc.Str( 2 );
                    if( pname == "Reference" )
                        comp.reference = pval;
                    else if( pname == "Value" )
                        comp.value = pval;
                    else if( pname == "MB_CONNECTOR" && ( pval == "1" || pval == "yes" || pval == "true" ) )
                        hasMbProp = true;
                }
                else if( ftag == "fp_text" )
                {
                    if( fc.Str( 1 ) == "reference" && comp.reference.empty() )
                        comp.reference = fc.Str( 2 );
                    else if( fc.Str( 1 ) == "value" && comp.value.empty() )
                        comp.value = fc.Str( 2 );
                }
                else if( ftag == "model" )
                {
                    if( comp.model_path.empty() )
                    {
                        comp.model_path = fc.Str( 1 );
                        if( const auto* off = fc.Find( "offset" ) )
                        {
                            if( const auto* xyz = off->Find( "xyz" ) )
                            {
                                comp.model_offset_mm = { xyz->Dbl( 1 ), xyz->Dbl( 2 ),
                                                         xyz->Dbl( 3 ) };
                            }
                        }
                        if( const auto* rot = fc.Find( "rotate" ) )
                        {
                            if( const auto* xyz = rot->Find( "xyz" ) )
                            {
                                comp.model_rotate_deg = { xyz->Dbl( 1 ), xyz->Dbl( 2 ),
                                                          xyz->Dbl( 3 ) };
                            }
                        }
                    }
                }
                else if( ftag == "pad" )
                {
                    ++padCount;
                    double px = 0.0, py = 0.0, sx = 1.5, sy = 1.5;
                    if( const auto* pat = fc.Find( "at" ) )
                    {
                        px = pat->Dbl( 1 );
                        py = pat->Dbl( 2 );
                    }
                    if( const auto* psz = fc.Find( "size" ) )
                    {
                        sx = psz->Dbl( 1, 1.5 );
                        sy = psz->Dbl( 2, 1.5 );
                    }
                    if( !hasPads )
                    {
                        pMinX = px - sx * 0.5;
                        pMaxX = px + sx * 0.5;
                        pMinY = py - sy * 0.5;
                        pMaxY = py + sy * 0.5;
                        hasPads = true;
                    }
                    else
                    {
                        pMinX = std::min( pMinX, px - sx * 0.5 );
                        pMaxX = std::max( pMaxX, px + sx * 0.5 );
                        pMinY = std::min( pMinY, py - sy * 0.5 );
                        pMaxY = std::max( pMaxY, py + sy * 0.5 );
                    }
                }
            }

            comp.pin_count = padCount;
            comp.is_connector = IsConnectorFootprint( comp.reference, comp.value, comp.footprint, hasMbProp );
            if( hasPads )
            {
                comp.width_mm = std::max( 2.5, ( pMaxX - pMinX ) + 2.0 );
                comp.depth_mm = std::max( 2.5, ( pMaxY - pMinY ) + 2.0 );
            }
            if( comp.is_connector )
            {
                comp.height_mm = 7.5;
            }
            else
            {
                const std::string refU = ToUpper( comp.reference );
                if( !refU.empty() && refU[0] == 'U' )
                    comp.height_mm = 2.8;
                else if( !refU.empty() && ( refU[0] == 'L' || refU[0] == 'C' ) )
                    comp.height_mm = 3.2;
                else
                    comp.height_mm = 1.4;
            }
            geom.components.push_back( std::move( comp ) );
        }
    }

    if( std::isfinite( minX ) && std::isfinite( maxX ) && maxX > minX && maxY > minY )
    {
        geom.min_x_mm = minX;
        geom.min_y_mm = minY;
        geom.max_x_mm = maxX;
        geom.max_y_mm = maxY;
        geom.valid = true;
    }

    return geom;
}

MB_MODULE DiscoverChildModule( const std::filesystem::path& aAnyChildFile,
                               const std::filesystem::path& aBaseDir,
                               const std::string&           aModuleIdOverride )
{
    std::filesystem::path proPath, schPath, pcbPath;
    ResolveChildProjectPaths( aAnyChildFile, proPath, schPath, pcbPath );

    MB_MODULE mod;
    const auto stem = aAnyChildFile.stem().string();
    mod.id = aModuleIdOverride.empty() ? stem : aModuleIdOverride;
    mod.title = stem;
    mod.project_path = MakeRelPath( proPath, aBaseDir );
    mod.sch_path = MakeRelPath( schPath, aBaseDir );
    mod.pcb_path = MakeRelPath( pcbPath, aBaseDir );
    mod.source_hash = ComputeChildSourceHash( pcbPath, schPath );

    if( pcbPath.empty() || !std::filesystem::exists( pcbPath ) )
        return mod;

    const std::string text = ReadFileText( pcbPath );
    if( text.empty() )
        return mod;

    NODE root = PARSER( text ).Parse();
    if( !root.is_list || root.Str( 0 ) != "kicad_pcb" )
        return mod;

    // Board geometry
    MB_PCB_GEOMETRY geom = ExtractPcbGeometry( pcbPath );
    if( geom.valid )
    {
        mod.board_w_mm = geom.max_x_mm - geom.min_x_mm;
        mod.board_h_mm = geom.max_y_mm - geom.min_y_mm;
        mod.board_thickness_mm = geom.thickness_mm;
    }

    // Collect top-level net table (net <id> "<name>")
    std::map<int, std::string> netTable;
    for( const auto& c : root.children )
    {
        if( c.is_list && c.Str( 0 ) == "net" && c.children.size() >= 3 )
        {
            try
            {
                int nid = std::stoi( c.Str( 1 ) );
                netTable[nid] = c.Str( 2 );
            }
            catch( ... )
            {
            }
        }
    }

    // Discover connector footprints
    for( const auto& c : root.children )
    {
        if( !c.is_list || c.Str( 0 ) != "footprint" )
            continue;

        MB_BOARD_ENTRY entry;
        entry.footprint = c.Str( 1 );
        if( const auto* layer = c.Find( "layer" ) )
            entry.side = ( layer->Str( 1 ) == "B.Cu" ) ? "bottom" : "top";
        if( const auto* at = c.Find( "at" ) )
        {
            entry.x_mm = at->Dbl( 1 );
            entry.y_mm = at->Dbl( 2 );
            entry.rot_deg = at->Dbl( 3, 0.0 );
        }

        bool                     hasMbProp = false;
        std::map<std::string, MB_PIN> uniquePins;

        for( const auto& fc : c.children )
        {
            if( !fc.is_list || fc.children.empty() )
                continue;
            const std::string ftag = fc.Str( 0 );
            if( ftag == "property" )
            {
                const std::string pname = fc.Str( 1 );
                const std::string pval = fc.Str( 2 );
                if( pname == "Reference" )
                    entry.reference = pval;
                else if( pname == "Value" )
                    entry.value = pval;
                else if( pname == "MB_CONNECTOR" && ( pval == "1" || pval == "yes" || pval == "true" ) )
                    hasMbProp = true;
            }
            else if( ftag == "fp_text" )
            {
                if( fc.Str( 1 ) == "reference" && entry.reference.empty() )
                    entry.reference = fc.Str( 2 );
                else if( fc.Str( 1 ) == "value" && entry.value.empty() )
                    entry.value = fc.Str( 2 );
            }
            else if( ftag == "pad" )
            {
                const std::string pinNum = fc.Str( 1 );
                if( pinNum.empty() )
                    continue;

                MB_PIN pin;
                pin.number = pinNum;
                pin.name = "Pin_" + pinNum;

                if( const auto* pat = fc.Find( "at" ) )
                {
                    pin.pad_x_mm = pat->Dbl( 1 );
                    pin.pad_y_mm = pat->Dbl( 2 );
                }
                if( const auto* pnet = fc.Find( "net" ) )
                {
                    std::string netName = pnet->Str( 2 );
                    if( netName.empty() )
                    {
                        try
                        {
                            int nid = std::stoi( pnet->Str( 1 ) );
                            if( auto it = netTable.find( nid ); it != netTable.end() )
                                netName = it->second;
                        }
                        catch( ... )
                        {
                        }
                    }
                    pin.net_name = netName;
                }
                if( const auto* pfun = fc.Find( "pinfunction" ) )
                    pin.name = pfun->Str( 1, pin.name );

                pin.electrical_type = ClassifyNetElectricalType( pin.net_name );

                // Avoid duplicate pads with the same pin number (keep first with non-empty net)
                auto it = uniquePins.find( pinNum );
                if( it == uniquePins.end() || ( it->second.net_name.empty() && !pin.net_name.empty() ) )
                    uniquePins[pinNum] = std::move( pin );
            }
        }

        if( !IsConnectorFootprint( entry.reference, entry.value, entry.footprint, hasMbProp ) )
            continue;

        for( auto& [num, pin] : uniquePins )
            entry.pins.push_back( std::move( pin ) );

        std::sort( entry.pins.begin(), entry.pins.end(),
                   []( const MB_PIN& a, const MB_PIN& b )
                   { return NaturalPinLess( a.number, b.number ); } );

        mod.entries.push_back( std::move( entry ) );
    }

    std::sort( mod.entries.begin(), mod.entries.end(),
               []( const MB_BOARD_ENTRY& a, const MB_BOARD_ENTRY& b )
               { return a.reference < b.reference; } );

    return mod;
}

std::vector<MB_PIN_MAPPING> AutoMapEntryPins( const MB_BOARD_ENTRY& aFrom,
                                              const MB_BOARD_ENTRY& aTo )
{
    std::vector<MB_PIN_MAPPING> mappings;
    const size_t                n = std::min( aFrom.pins.size(), aTo.pins.size() );
    mappings.reserve( n );

    for( size_t i = 0; i < n; ++i )
    {
        MB_PIN_MAPPING pm;
        pm.from_pin = aFrom.pins[i].number;
        pm.to_pin = aTo.pins[i].number;
        pm.from_net = aFrom.pins[i].net_name;
        pm.to_net = aTo.pins[i].net_name;
        pm.system_net = !pm.from_net.empty() ? pm.from_net : pm.to_net;
        mappings.push_back( std::move( pm ) );
    }
    return mappings;
}

} // namespace MULTIBOARD
