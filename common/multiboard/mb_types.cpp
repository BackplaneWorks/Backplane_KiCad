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

#include <multiboard/mb_types.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace MULTIBOARD
{

namespace
{

std::string QuoteSExpr( const std::string& aStr )
{
    std::string out = "\"";
    for( char c : aStr )
    {
        if( c == '\\' || c == '"' )
            out.push_back( '\\' );
        else if( c == '\n' )
        {
            out += "\\n";
            continue;
        }
        else if( c == '\r' )
            continue;
        out.push_back( c );
    }
    out.push_back( '"' );
    return out;
}

std::string FmtDouble( double aVal )
{
    if( std::abs( aVal ) < 1e-9 )
        aVal = 0.0;
    std::ostringstream oss;
    oss << std::fixed << std::setprecision( 4 ) << aVal;
    std::string s = oss.str();
    while( !s.empty() && s.back() == '0' )
        s.pop_back();
    if( !s.empty() && s.back() == '.' )
        s.pop_back();
    return s.empty() ? "0" : s;
}

// Lightweight, self-contained KiCad S-expression AST for .kicad_mbsch and .kicad_mbasm
struct SEXPR_NODE
{
    bool                    is_list = false;
    std::string             atom;
    std::vector<SEXPR_NODE> children;

    const SEXPR_NODE* FindChild( const std::string& aKey ) const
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

    std::string StringArg( size_t aIdx, const std::string& aDefault = "" ) const
    {
        if( aIdx < children.size() && !children[aIdx].is_list )
            return children[aIdx].atom;
        return aDefault;
    }

    double DoubleArg( size_t aIdx, double aDefault = 0.0 ) const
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
        return aDefault;
    }

    int IntArg( size_t aIdx, int aDefault = 0 ) const
    {
        if( aIdx < children.size() && !children[aIdx].is_list )
        {
            try
            {
                return std::stoi( children[aIdx].atom );
            }
            catch( ... )
            {
            }
        }
        return aDefault;
    }

    bool BoolArg( size_t aIdx, bool aDefault = false ) const
    {
        std::string v = StringArg( aIdx );
        if( v == "yes" || v == "true" || v == "1" )
            return true;
        if( v == "no" || v == "false" || v == "0" )
            return false;
        return aDefault;
    }
};

class SEXPR_PARSER
{
public:
    explicit SEXPR_PARSER( const std::string& aText ) : m_text( aText ) {}

    SEXPR_NODE Parse()
    {
        SkipWs();
        if( m_pos >= m_text.size() || m_text[m_pos] != '(' )
            throw std::runtime_error( "Expected '(' at start of S-expression" );
        return ParseNode();
    }

private:
    void SkipWs()
    {
        while( m_pos < m_text.size() )
        {
            char c = m_text[m_pos];
            if( std::isspace( static_cast<unsigned char>( c ) ) )
            {
                ++m_pos;
            }
            else if( c == '#' || c == ';' )
            {
                while( m_pos < m_text.size() && m_text[m_pos] != '\n' )
                    ++m_pos;
            }
            else
            {
                break;
            }
        }
    }

    SEXPR_NODE ParseNode()
    {
        SkipWs();
        if( m_pos >= m_text.size() )
            throw std::runtime_error( "Unexpected end of S-expression" );

        if( m_text[m_pos] == '(' )
        {
            ++m_pos;
            SEXPR_NODE node;
            node.is_list = true;
            while( true )
            {
                SkipWs();
                if( m_pos >= m_text.size() )
                    throw std::runtime_error( "Unterminated S-expression list" );
                if( m_text[m_pos] == ')' )
                {
                    ++m_pos;
                    break;
                }
                node.children.push_back( ParseNode() );
            }
            return node;
        }

        if( m_text[m_pos] == '"' )
        {
            ++m_pos;
            std::string val;
            while( m_pos < m_text.size() && m_text[m_pos] != '"' )
            {
                if( m_text[m_pos] == '\\' && m_pos + 1 < m_text.size() )
                {
                    ++m_pos;
                    char esc = m_text[m_pos++];
                    if( esc == 'n' )
                        val.push_back( '\n' );
                    else if( esc == 't' )
                        val.push_back( '\t' );
                    else
                        val.push_back( esc );
                }
                else
                {
                    val.push_back( m_text[m_pos++] );
                }
            }
            if( m_pos >= m_text.size() )
                throw std::runtime_error( "Unterminated quoted string in S-expression" );
            ++m_pos; // closing quote
            SEXPR_NODE node;
            node.is_list = false;
            node.atom = std::move( val );
            return node;
        }

        size_t start = m_pos;
        while( m_pos < m_text.size()
               && !std::isspace( static_cast<unsigned char>( m_text[m_pos] ) )
               && m_text[m_pos] != '(' && m_text[m_pos] != ')' )
        {
            ++m_pos;
        }
        SEXPR_NODE node;
        node.is_list = false;
        node.atom = m_text.substr( start, m_pos - start );
        return node;
    }

    const std::string& m_text;
    size_t             m_pos = 0;
};

std::string ToUpper( std::string aStr )
{
    std::transform( aStr.begin(), aStr.end(), aStr.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
    return aStr;
}

} // namespace

const MB_PIN* MB_BOARD_ENTRY::FindPin( const std::string& aPinNumber ) const
{
    for( const auto& p : pins )
    {
        if( p.number == aPinNumber )
            return &p;
    }
    return nullptr;
}

MB_PIN* MB_BOARD_ENTRY::FindPin( const std::string& aPinNumber )
{
    for( auto& p : pins )
    {
        if( p.number == aPinNumber )
            return &p;
    }
    return nullptr;
}

const MB_BOARD_ENTRY* MB_MODULE::FindEntry( const std::string& aRef ) const
{
    for( const auto& e : entries )
    {
        if( e.reference == aRef )
            return &e;
    }
    return nullptr;
}

MB_BOARD_ENTRY* MB_MODULE::FindEntry( const std::string& aRef )
{
    for( auto& e : entries )
    {
        if( e.reference == aRef )
            return &e;
    }
    return nullptr;
}

const MB_MODULE* MB_SCHEMATIC::FindModule( const std::string& aId ) const
{
    for( const auto& m : modules )
    {
        if( m.id == aId )
            return &m;
    }
    return nullptr;
}

MB_MODULE* MB_SCHEMATIC::FindModule( const std::string& aId )
{
    for( auto& m : modules )
    {
        if( m.id == aId )
            return &m;
    }
    return nullptr;
}

const MB_CONNECTION* MB_SCHEMATIC::FindConnection( const std::string& aId ) const
{
    for( const auto& c : connections )
    {
        if( c.id == aId )
            return &c;
    }
    return nullptr;
}

MB_CONNECTION* MB_SCHEMATIC::FindConnection( const std::string& aId )
{
    for( auto& c : connections )
    {
        if( c.id == aId )
            return &c;
    }
    return nullptr;
}

std::filesystem::path MB_SCHEMATIC::ResolvePath( const std::string& aRelOrAbs ) const
{
    if( aRelOrAbs.empty() )
        return {};
    std::filesystem::path p( aRelOrAbs );
    if( p.is_absolute() || base_dir.empty() )
        return p;
    return std::filesystem::weakly_canonical( base_dir / p );
}

std::string MB_SCHEMATIC::ToSExpr() const
{
    std::ostringstream out;
    out << "(kicad_mbsch\n";
    out << "  (version " << version << ")\n";
    out << "  (generator " << QuoteSExpr( generator ) << ")\n";
    if( !title.empty() )
        out << "  (title " << QuoteSExpr( title ) << ")\n";
    if( !assembly_path.empty() )
        out << "  (assembly " << QuoteSExpr( assembly_path ) << ")\n";

    for( const auto& mod : modules )
    {
        out << "\n  (module " << QuoteSExpr( mod.id ) << "\n";
        if( !mod.title.empty() )
            out << "    (title " << QuoteSExpr( mod.title ) << ")\n";
        if( !mod.project_path.empty() )
            out << "    (project " << QuoteSExpr( mod.project_path ) << ")\n";
        if( !mod.sch_path.empty() )
            out << "    (schematic " << QuoteSExpr( mod.sch_path ) << ")\n";
        if( !mod.pcb_path.empty() )
            out << "    (pcb " << QuoteSExpr( mod.pcb_path ) << ")\n";
        if( !mod.source_hash.empty() )
            out << "    (source_hash " << QuoteSExpr( mod.source_hash ) << ")\n";
        out << "    (at " << FmtDouble( mod.sch_x_mm ) << " " << FmtDouble( mod.sch_y_mm ) << ")\n";
        out << "    (size " << FmtDouble( mod.sch_w_mm ) << " " << FmtDouble( mod.sch_h_mm ) << ")\n";
        out << "    (board_size " << FmtDouble( mod.board_w_mm ) << " " << FmtDouble( mod.board_h_mm )
            << " " << FmtDouble( mod.board_thickness_mm ) << ")\n";

        for( const auto& entry : mod.entries )
        {
            out << "    (entry " << QuoteSExpr( entry.reference ) << "\n";
            if( !entry.value.empty() )
                out << "      (value " << QuoteSExpr( entry.value ) << ")\n";
            if( !entry.footprint.empty() )
                out << "      (footprint " << QuoteSExpr( entry.footprint ) << ")\n";
            out << "      (side " << QuoteSExpr( entry.side ) << ")\n";
            out << "      (pcb_at " << FmtDouble( entry.x_mm ) << " " << FmtDouble( entry.y_mm )
                << " " << FmtDouble( entry.rot_deg ) << " " << FmtDouble( entry.height_mm ) << ")\n";
            for( const auto& pin : entry.pins )
            {
                out << "      (pin " << QuoteSExpr( pin.number ) << " " << QuoteSExpr( pin.name )
                    << " " << QuoteSExpr( pin.net_name ) << " "
                    << PinTypeToString( pin.electrical_type ) << " "
                    << FmtDouble( pin.pad_x_mm ) << " " << FmtDouble( pin.pad_y_mm ) << ")\n";
            }
            out << "    )\n";
        }
        out << "  )\n";
    }

    for( const auto& conn : connections )
    {
        out << "\n  (connection " << QuoteSExpr( conn.id ) << "\n";
        if( !conn.label.empty() )
            out << "    (label " << QuoteSExpr( conn.label ) << ")\n";
        out << "    (type " << ConnTypeToString( conn.type ) << ")\n";
        out << "    (from " << QuoteSExpr( conn.from_module ) << " "
            << QuoteSExpr( conn.from_entry ) << ")\n";
        out << "    (to " << QuoteSExpr( conn.to_module ) << " "
            << QuoteSExpr( conn.to_entry ) << ")\n";
        if( conn.cable_length_mm > 0.0 )
            out << "    (cable_length " << FmtDouble( conn.cable_length_mm ) << ")\n";
        if( !conn.wire_gauge.empty() )
            out << "    (wire_gauge " << QuoteSExpr( conn.wire_gauge ) << ")\n";

        for( const auto& pm : conn.pin_mappings )
        {
            out << "    (pin_map " << QuoteSExpr( pm.from_pin ) << " " << QuoteSExpr( pm.to_pin )
                << " (from_net " << QuoteSExpr( pm.from_net ) << ")"
                << " (to_net " << QuoteSExpr( pm.to_net ) << ")"
                << " (system_net " << QuoteSExpr( pm.system_net ) << ")"
                << " (swapped " << ( pm.swapped ? "yes" : "no" ) << "))\n";
        }
        out << "  )\n";
    }

    out << ")\n";
    return out.str();
}

MB_SCHEMATIC MB_SCHEMATIC::FromSExpr( const std::string& aText )
{
    SEXPR_PARSER parser( aText );
    SEXPR_NODE   root = parser.Parse();
    if( !root.is_list || root.children.empty() || root.StringArg( 0 ) != "kicad_mbsch" )
        throw std::runtime_error( "Not a valid kicad_mbsch S-expression" );

    MB_SCHEMATIC sch;
    if( const auto* v = root.FindChild( "version" ) )
        sch.version = v->IntArg( 1, sch.version );
    if( const auto* g = root.FindChild( "generator" ) )
        sch.generator = g->StringArg( 1, sch.generator );
    if( const auto* t = root.FindChild( "title" ) )
        sch.title = t->StringArg( 1 );
    if( const auto* a = root.FindChild( "assembly" ) )
        sch.assembly_path = a->StringArg( 1 );

    for( const auto& child : root.children )
    {
        if( !child.is_list || child.children.empty() )
            continue;
        const std::string tag = child.StringArg( 0 );

        if( tag == "module" )
        {
            MB_MODULE mod;
            mod.id = child.StringArg( 1 );
            if( const auto* n = child.FindChild( "title" ) )
                mod.title = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "project" ) )
                mod.project_path = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "schematic" ) )
                mod.sch_path = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "pcb" ) )
                mod.pcb_path = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "source_hash" ) )
                mod.source_hash = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "at" ) )
            {
                mod.sch_x_mm = n->DoubleArg( 1, 20.0 );
                mod.sch_y_mm = n->DoubleArg( 2, 20.0 );
            }
            if( const auto* n = child.FindChild( "size" ) )
            {
                mod.sch_w_mm = n->DoubleArg( 1, 70.0 );
                mod.sch_h_mm = n->DoubleArg( 2, 50.0 );
            }
            if( const auto* n = child.FindChild( "board_size" ) )
            {
                mod.board_w_mm = n->DoubleArg( 1, 80.0 );
                mod.board_h_mm = n->DoubleArg( 2, 50.0 );
                mod.board_thickness_mm = n->DoubleArg( 3, 1.6 );
            }

            for( const auto& mc : child.children )
            {
                if( !mc.is_list || mc.StringArg( 0 ) != "entry" )
                    continue;
                MB_BOARD_ENTRY entry;
                entry.reference = mc.StringArg( 1 );
                if( const auto* n = mc.FindChild( "value" ) )
                    entry.value = n->StringArg( 1 );
                if( const auto* n = mc.FindChild( "footprint" ) )
                    entry.footprint = n->StringArg( 1 );
                if( const auto* n = mc.FindChild( "side" ) )
                    entry.side = n->StringArg( 1, "top" );
                if( const auto* n = mc.FindChild( "pcb_at" ) )
                {
                    entry.x_mm = n->DoubleArg( 1, 0.0 );
                    entry.y_mm = n->DoubleArg( 2, 0.0 );
                    entry.rot_deg = n->DoubleArg( 3, 0.0 );
                    entry.height_mm = n->DoubleArg( 4, 6.0 );
                }
                for( const auto& pc : mc.children )
                {
                    if( !pc.is_list || pc.StringArg( 0 ) != "pin" )
                        continue;
                    MB_PIN pin;
                    pin.number = pc.StringArg( 1 );
                    pin.name = pc.StringArg( 2 );
                    pin.net_name = pc.StringArg( 3 );
                    pin.electrical_type = PinTypeFromString( pc.StringArg( 4, "passive" ) );
                    pin.pad_x_mm = pc.DoubleArg( 5, 0.0 );
                    pin.pad_y_mm = pc.DoubleArg( 6, 0.0 );
                    entry.pins.push_back( std::move( pin ) );
                }
                mod.entries.push_back( std::move( entry ) );
            }
            sch.modules.push_back( std::move( mod ) );
        }
        else if( tag == "connection" )
        {
            MB_CONNECTION conn;
            conn.id = child.StringArg( 1 );
            if( const auto* n = child.FindChild( "label" ) )
                conn.label = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "type" ) )
                conn.type = ConnTypeFromString( n->StringArg( 1, "direct" ) );
            if( const auto* n = child.FindChild( "from" ) )
            {
                conn.from_module = n->StringArg( 1 );
                conn.from_entry = n->StringArg( 2 );
            }
            if( const auto* n = child.FindChild( "to" ) )
            {
                conn.to_module = n->StringArg( 1 );
                conn.to_entry = n->StringArg( 2 );
            }
            if( const auto* n = child.FindChild( "cable_length" ) )
                conn.cable_length_mm = n->DoubleArg( 1, 0.0 );
            if( const auto* n = child.FindChild( "wire_gauge" ) )
                conn.wire_gauge = n->StringArg( 1 );

            for( const auto& pmc : child.children )
            {
                if( !pmc.is_list || pmc.StringArg( 0 ) != "pin_map" )
                    continue;
                MB_PIN_MAPPING pm;
                pm.from_pin = pmc.StringArg( 1 );
                pm.to_pin = pmc.StringArg( 2 );
                if( const auto* n = pmc.FindChild( "from_net" ) )
                    pm.from_net = n->StringArg( 1 );
                if( const auto* n = pmc.FindChild( "to_net" ) )
                    pm.to_net = n->StringArg( 1 );
                if( const auto* n = pmc.FindChild( "system_net" ) )
                    pm.system_net = n->StringArg( 1 );
                if( const auto* n = pmc.FindChild( "swapped" ) )
                    pm.swapped = n->BoolArg( 1, false );
                conn.pin_mappings.push_back( std::move( pm ) );
            }
            sch.connections.push_back( std::move( conn ) );
        }
    }
    return sch;
}

MB_SCHEMATIC MB_SCHEMATIC::Load( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath );
    if( !in )
        throw std::runtime_error( "Cannot open multi-board schematic: " + aPath.string() );
    std::ostringstream buf;
    buf << in.rdbuf();
    MB_SCHEMATIC sch = FromSExpr( buf.str() );
    sch.base_dir = std::filesystem::absolute( aPath ).parent_path();
    return sch;
}

void MB_SCHEMATIC::Save( const std::filesystem::path& aPath ) const
{
    const auto tmp = std::filesystem::path( aPath.string() + ".tmp" );
    {
        std::ofstream out( tmp, std::ios::trunc );
        if( !out )
            throw std::runtime_error( "Cannot write multi-board schematic: " + aPath.string() );
        out << ToSExpr();
        out.flush();
        if( !out )
            throw std::runtime_error( "Failed flushing multi-board schematic: " + aPath.string() );
    }
    std::filesystem::rename( tmp, aPath );
}

const MB_ASM_INSTANCE* MB_ASSEMBLY::FindInstance( const std::string& aId ) const
{
    for( const auto& i : instances )
    {
        if( i.id == aId )
            return &i;
    }
    return nullptr;
}

MB_ASM_INSTANCE* MB_ASSEMBLY::FindInstance( const std::string& aId )
{
    for( auto& i : instances )
    {
        if( i.id == aId )
            return &i;
    }
    return nullptr;
}

std::filesystem::path MB_ASSEMBLY::ResolvePath( const std::string& aRelOrAbs ) const
{
    if( aRelOrAbs.empty() )
        return {};
    std::filesystem::path p( aRelOrAbs );
    if( p.is_absolute() || base_dir.empty() )
        return p;
    return std::filesystem::weakly_canonical( base_dir / p );
}

std::string MB_ASSEMBLY::ToSExpr() const
{
    std::ostringstream out;
    out << "(kicad_mbasm\n";
    out << "  (version " << version << ")\n";
    out << "  (generator " << QuoteSExpr( generator ) << ")\n";
    if( !name.empty() )
        out << "  (name " << QuoteSExpr( name ) << ")\n";
    if( !schematic_path.empty() )
        out << "  (schematic " << QuoteSExpr( schematic_path ) << ")\n";

    for( const auto& inst : instances )
    {
        out << "\n  (board_instance " << QuoteSExpr( inst.id ) << "\n";
        if( !inst.module_id.empty() )
            out << "    (module " << QuoteSExpr( inst.module_id ) << ")\n";
        out << "    (pcb " << QuoteSExpr( inst.pcb_path ) << ")\n";
        out << "    (fixed " << ( inst.fixed ? "yes" : "no" ) << ")\n";
        out << "    (translation " << FmtDouble( inst.transform.translation_mm[0] ) << " "
            << FmtDouble( inst.transform.translation_mm[1] ) << " "
            << FmtDouble( inst.transform.translation_mm[2] ) << ")\n";
        out << "    (rotation " << FmtDouble( inst.transform.rotation_deg[0] ) << " "
            << FmtDouble( inst.transform.rotation_deg[1] ) << " "
            << FmtDouble( inst.transform.rotation_deg[2] ) << ")\n";
        out << "  )\n";
    }

    for( const auto& mate : mates )
    {
        out << "\n  (connector_mate " << QuoteSExpr( mate.id ) << "\n";
        out << "    (from " << QuoteSExpr( mate.from_instance ) << " "
            << QuoteSExpr( mate.from_connector ) << ")\n";
        out << "    (to " << QuoteSExpr( mate.to_instance ) << " "
            << QuoteSExpr( mate.to_connector ) << ")\n";
        out << "    (standoff " << FmtDouble( mate.standoff_mm ) << ")\n";
        out << "    (offset " << FmtDouble( mate.offset_x_mm ) << " "
            << FmtDouble( mate.offset_y_mm ) << ")\n";
        out << "    (flip " << ( mate.flip ? "yes" : "no" ) << ")\n";
        out << "    (rotate " << FmtDouble( mate.rotate_deg ) << ")\n";
        out << "  )\n";
    }

    out << ")\n";
    return out.str();
}

MB_ASSEMBLY MB_ASSEMBLY::FromSExpr( const std::string& aText )
{
    SEXPR_PARSER parser( aText );
    SEXPR_NODE   root = parser.Parse();
    if( !root.is_list || root.children.empty() || root.StringArg( 0 ) != "kicad_mbasm" )
        throw std::runtime_error( "Not a valid kicad_mbasm S-expression" );

    MB_ASSEMBLY asmb;
    if( const auto* v = root.FindChild( "version" ) )
        asmb.version = v->IntArg( 1, asmb.version );
    if( const auto* g = root.FindChild( "generator" ) )
        asmb.generator = g->StringArg( 1, asmb.generator );
    if( const auto* n = root.FindChild( "name" ) )
        asmb.name = n->StringArg( 1 );
    if( const auto* s = root.FindChild( "schematic" ) )
        asmb.schematic_path = s->StringArg( 1 );

    for( const auto& child : root.children )
    {
        if( !child.is_list || child.children.empty() )
            continue;
        const std::string tag = child.StringArg( 0 );

        if( tag == "board_instance" )
        {
            MB_ASM_INSTANCE inst;
            inst.id = child.StringArg( 1 );
            if( const auto* n = child.FindChild( "module" ) )
                inst.module_id = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "pcb" ) )
                inst.pcb_path = n->StringArg( 1 );
            if( const auto* n = child.FindChild( "fixed" ) )
                inst.fixed = n->BoolArg( 1, false );
            if( const auto* n = child.FindChild( "translation" ) )
            {
                inst.transform.translation_mm = { n->DoubleArg( 1 ), n->DoubleArg( 2 ),
                                                  n->DoubleArg( 3 ) };
            }
            if( const auto* n = child.FindChild( "rotation" ) )
            {
                inst.transform.rotation_deg = { n->DoubleArg( 1 ), n->DoubleArg( 2 ),
                                                n->DoubleArg( 3 ) };
            }
            asmb.instances.push_back( std::move( inst ) );
        }
        else if( tag == "connector_mate" )
        {
            MB_CONNECTOR_MATE mate;
            mate.id = child.StringArg( 1 );
            if( const auto* n = child.FindChild( "from" ) )
            {
                mate.from_instance = n->StringArg( 1 );
                mate.from_connector = n->StringArg( 2 );
            }
            if( const auto* n = child.FindChild( "to" ) )
            {
                mate.to_instance = n->StringArg( 1 );
                mate.to_connector = n->StringArg( 2 );
            }
            if( const auto* n = child.FindChild( "standoff" ) )
                mate.standoff_mm = n->DoubleArg( 1, 8.0 );
            if( const auto* n = child.FindChild( "offset" ) )
            {
                mate.offset_x_mm = n->DoubleArg( 1, 0.0 );
                mate.offset_y_mm = n->DoubleArg( 2, 0.0 );
            }
            if( const auto* n = child.FindChild( "flip" ) )
                mate.flip = n->BoolArg( 1, true );
            if( const auto* n = child.FindChild( "rotate" ) )
                mate.rotate_deg = n->DoubleArg( 1, 0.0 );
            asmb.mates.push_back( std::move( mate ) );
        }
    }
    return asmb;
}

MB_ASSEMBLY MB_ASSEMBLY::Load( const std::filesystem::path& aPath )
{
    std::ifstream in( aPath );
    if( !in )
        throw std::runtime_error( "Cannot open multi-board assembly: " + aPath.string() );
    std::ostringstream buf;
    buf << in.rdbuf();
    MB_ASSEMBLY asmb = FromSExpr( buf.str() );
    asmb.base_dir = std::filesystem::absolute( aPath ).parent_path();
    return asmb;
}

void MB_ASSEMBLY::Save( const std::filesystem::path& aPath ) const
{
    const auto tmp = std::filesystem::path( aPath.string() + ".tmp" );
    {
        std::ofstream out( tmp, std::ios::trunc );
        if( !out )
            throw std::runtime_error( "Cannot write multi-board assembly: " + aPath.string() );
        out << ToSExpr();
        out.flush();
        if( !out )
            throw std::runtime_error( "Failed flushing multi-board assembly: " + aPath.string() );
    }
    std::filesystem::rename( tmp, aPath );
}

std::string ConnTypeToString( CONN_TYPE aType )
{
    switch( aType )
    {
    case CONN_TYPE::DIRECT:  return "direct";
    case CONN_TYPE::WIRE:    return "wire";
    case CONN_TYPE::CABLE:   return "cable";
    case CONN_TYPE::HARNESS: return "harness";
    }
    return "direct";
}

CONN_TYPE ConnTypeFromString( const std::string& aStr )
{
    const std::string s = ToUpper( aStr );
    if( s == "WIRE" )
        return CONN_TYPE::WIRE;
    if( s == "CABLE" )
        return CONN_TYPE::CABLE;
    if( s == "HARNESS" )
        return CONN_TYPE::HARNESS;
    return CONN_TYPE::DIRECT;
}

std::string PinTypeToString( PIN_ELECTRICAL_TYPE aType )
{
    switch( aType )
    {
    case PIN_ELECTRICAL_TYPE::PASSIVE:       return "passive";
    case PIN_ELECTRICAL_TYPE::POWER_IN:      return "power_in";
    case PIN_ELECTRICAL_TYPE::POWER_OUT:     return "power_out";
    case PIN_ELECTRICAL_TYPE::GROUND:        return "ground";
    case PIN_ELECTRICAL_TYPE::SIGNAL_IN:     return "input";
    case PIN_ELECTRICAL_TYPE::SIGNAL_OUT:    return "output";
    case PIN_ELECTRICAL_TYPE::BIDIRECTIONAL: return "bidirectional";
    case PIN_ELECTRICAL_TYPE::UNCONNECTED:   return "unconnected";
    }
    return "passive";
}

PIN_ELECTRICAL_TYPE PinTypeFromString( const std::string& aStr )
{
    const std::string s = ToUpper( aStr );
    if( s == "POWER_IN" || s == "PWR_IN" )
        return PIN_ELECTRICAL_TYPE::POWER_IN;
    if( s == "POWER_OUT" || s == "PWR_OUT" )
        return PIN_ELECTRICAL_TYPE::POWER_OUT;
    if( s == "GROUND" || s == "GND" )
        return PIN_ELECTRICAL_TYPE::GROUND;
    if( s == "INPUT" || s == "SIGNAL_IN" )
        return PIN_ELECTRICAL_TYPE::SIGNAL_IN;
    if( s == "OUTPUT" || s == "SIGNAL_OUT" )
        return PIN_ELECTRICAL_TYPE::SIGNAL_OUT;
    if( s == "BIDIRECTIONAL" || s == "BIDI" )
        return PIN_ELECTRICAL_TYPE::BIDIRECTIONAL;
    if( s == "UNCONNECTED" || s == "NC" )
        return PIN_ELECTRICAL_TYPE::UNCONNECTED;
    return PIN_ELECTRICAL_TYPE::PASSIVE;
}

std::string ErcCodeToString( ERC_CODE aCode )
{
    switch( aCode )
    {
    case ERC_CODE::OK:                     return "OK";
    case ERC_CODE::PIN_COUNT_MISMATCH:     return "PIN_COUNT_MISMATCH";
    case ERC_CODE::NET_NAME_CONFLICT:      return "NET_NAME_CONFLICT";
    case ERC_CODE::POWER_GROUND_SHORT:     return "POWER_GROUND_SHORT";
    case ERC_CODE::UNCONNECTED_MATING_PIN: return "UNCONNECTED_MATING_PIN";
    case ERC_CODE::STALE_CHILD_BOARD:      return "STALE_CHILD_BOARD";
    case ERC_CODE::REVERSED_PINOUT:        return "REVERSED_PINOUT";
    }
    return "OK";
}

std::string ErcSeverityToString( ERC_SEVERITY aSev )
{
    switch( aSev )
    {
    case ERC_SEVERITY::INFO:    return "info";
    case ERC_SEVERITY::WARNING: return "warning";
    case ERC_SEVERITY::ERROR:   return "error";
    }
    return "error";
}

PIN_ELECTRICAL_TYPE ClassifyNetElectricalType( const std::string& aNetName )
{
    if( aNetName.empty() )
        return PIN_ELECTRICAL_TYPE::UNCONNECTED;

    std::string u = ToUpper( aNetName );
    // Strip leading '/' from hierarchical net names
    while( !u.empty() && u.front() == '/' )
        u.erase( u.begin() );

    if( u.rfind( "UNCONNECTED-", 0 ) == 0 || u == "NC" || u == "N/C" || u == "NO_CONNECT" )
        return PIN_ELECTRICAL_TYPE::UNCONNECTED;

    if( u == "GND" || u == "AGND" || u == "DGND" || u == "PGND" || u == "VSS" || u == "AVSS"
        || u == "DVSS" || u == "GNDREF" || u == "GNDA" || u == "GNDD" || u == "EARTH"
        || u == "CHASSIS" || u.rfind( "GND_", 0 ) == 0 || u.find( "_GND" ) != std::string::npos )
    {
        return PIN_ELECTRICAL_TYPE::GROUND;
    }

    if( u[0] == '+' || u == "VCC" || u == "VDD" || u == "VDDA" || u == "VDDD" || u == "VBUS"
        || u == "VBAT" || u == "VIN" || u == "VOUT" || u == "VSYS" || u == "VREF"
        || u.rfind( "VCC_", 0 ) == 0 || u.rfind( "VDD_", 0 ) == 0 || u.rfind( "3V3", 0 ) == 0
        || u.rfind( "5V", 0 ) == 0 || u.rfind( "12V", 0 ) == 0 || u.rfind( "1V8", 0 ) == 0
        || u.rfind( "24V", 0 ) == 0 || u.rfind( "PWR_", 0 ) == 0 )
    {
        return PIN_ELECTRICAL_TYPE::POWER_IN;
    }

    return PIN_ELECTRICAL_TYPE::BIDIRECTIONAL;
}

} // namespace MULTIBOARD
