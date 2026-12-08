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

#include "multiboard_erc.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <tuple>


namespace
{
std::string leaf( const std::string& aNet )
{
    const size_t slash = aNet.find_last_of( '/' );
    return slash == std::string::npos ? aNet : aNet.substr( slash + 1 );
}


/// Normalised signal name used to compare nets across boards: no path, no leading '+',
/// case-insensitive.  Empty for unconnected and auto-generated names.
std::string signalKey( const std::string& aNet )
{
    if( aNet.empty() || MbIsAutoNet( aNet ) )
        return {};

    std::string n = leaf( aNet );

    if( !n.empty() && n[0] == '+' )
        n.erase( 0, 1 );

    std::transform( n.begin(), n.end(), n.begin(),
                    []( unsigned char c ) { return static_cast<char>( std::toupper( c ) ); } );
    return n;
}


bool hasNet( const std::string& aNet )
{
    return !aNet.empty() && leaf( aNet ).rfind( "unconnected-(", 0 ) != 0;
}


std::string where( const std::string& aModule, const std::string& aRef, const std::string& aPin )
{
    return aModule + " " + aRef + ( aPin.empty() ? std::string() : "." + aPin );
}


std::string show( const std::string& aNet )
{
    return aNet.empty() ? std::string( "<no net>" ) : leaf( aNet );
}
} // namespace


std::string MbErcCodeToken( MB_ERC_CODE aCode )
{
    switch( aCode )
    {
    case MB_ERC_CODE::PIN_COUNT_MISMATCH:     return "pin_count_mismatch";
    case MB_ERC_CODE::NET_NAME_CONFLICT:      return "net_name_conflict";
    case MB_ERC_CODE::POWER_GROUND_SHORT:     return "power_ground_short";
    case MB_ERC_CODE::POWER_RAIL_CONFLICT:    return "power_rail_conflict";
    case MB_ERC_CODE::UNCONNECTED_MATING_PIN: return "unconnected_mating_pin";
    case MB_ERC_CODE::STALE_CHILD:            return "stale_child";
    case MB_ERC_CODE::REVERSED_PINOUT:        return "reversed_pinout";
    case MB_ERC_CODE::MISSING_ENTRY:          return "missing_entry";
    case MB_ERC_CODE::MISSING_CHILD:          return "missing_child";
    case MB_ERC_CODE::MISSING_PIN:            return "missing_pin";
    }

    return "unknown";
}


std::string MbErcCodeTitle( MB_ERC_CODE aCode )
{
    switch( aCode )
    {
    case MB_ERC_CODE::PIN_COUNT_MISMATCH:     return "Pin count mismatch";
    case MB_ERC_CODE::NET_NAME_CONFLICT:      return "Signal name conflict";
    case MB_ERC_CODE::POWER_GROUND_SHORT:     return "Power to ground short";
    case MB_ERC_CODE::POWER_RAIL_CONFLICT:    return "Power rail conflict";
    case MB_ERC_CODE::UNCONNECTED_MATING_PIN: return "Unconnected mating pin";
    case MB_ERC_CODE::STALE_CHILD:            return "Stale child board";
    case MB_ERC_CODE::REVERSED_PINOUT:        return "Reversed connector pinout";
    case MB_ERC_CODE::MISSING_ENTRY:          return "Missing board entry";
    case MB_ERC_CODE::MISSING_CHILD:          return "Missing child board";
    case MB_ERC_CODE::MISSING_PIN:            return "Missing pin";
    }

    return "Unknown";
}


std::string MbLinkStatusLabel( MB_LINK_STATUS aStatus )
{
    switch( aStatus )
    {
    case MB_LINK_STATUS::OK:            return "OK";
    case MB_LINK_STATUS::SPARE:         return "Spare (both open)";
    case MB_LINK_STATUS::AUTO_NAMED:    return "Auto-named: ECO renames";
    case MB_LINK_STATUS::NET_CONFLICT:  return "Name conflict";
    case MB_LINK_STATUS::POWER_SHORT:   return "Power/GND short";
    case MB_LINK_STATUS::RAIL_CONFLICT: return "Rail conflict";
    case MB_LINK_STATUS::UNCONNECTED:   return "Unconnected";
    case MB_LINK_STATUS::MISSING_PIN:   return "Missing pin";
    }

    return "";
}


MB_LINK_STATUS MbClassifyLink( const std::string& aFromNet, const std::string& aToNet )
{
    const bool fromHas = hasNet( aFromNet );
    const bool toHas = hasNet( aToNet );

    if( !fromHas && !toHas )
        return MB_LINK_STATUS::SPARE;   // spare pin on both sides

    if( fromHas != toHas )
        return MB_LINK_STATUS::UNCONNECTED;

    const bool fromGnd = MbIsGroundNet( aFromNet ), toGnd = MbIsGroundNet( aToNet );
    const bool fromPwr = MbIsPowerNet( aFromNet ), toPwr = MbIsPowerNet( aToNet );

    if( ( fromGnd && toPwr ) || ( fromPwr && toGnd ) )
        return MB_LINK_STATUS::POWER_SHORT;

    const std::string a = signalKey( aFromNet ), b = signalKey( aToNet );

    if( fromPwr && toPwr && a != b )
        return MB_LINK_STATUS::RAIL_CONFLICT;

    // Two user-named nets with different names.  An auto-named net on either side simply takes
    // the other side's name (that is what "Update Child Boards" does).
    if( !a.empty() && !b.empty() && a != b )
        return MB_LINK_STATUS::NET_CONFLICT;

    if( a.empty() != b.empty() )
        return MB_LINK_STATUS::AUTO_NAMED;

    return MB_LINK_STATUS::OK;
}


std::vector<MB_LINK_ROW> MbConnectionRows( const MB_SYSTEM& aSystem )
{
    std::vector<MB_LINK_ROW> rows;
    std::map<std::string, std::string> systemNetOfPin;

    for( const MB_SYSTEM_NET& net : MbPropagateNets( aSystem ) )
    {
        for( const std::string& pin : net.pins )
            systemNetOfPin[pin] = net.name;
    }

    for( size_t ci = 0; ci < aSystem.connections.size(); ++ci )
    {
        const MB_CONNECTION& c = aSystem.connections[ci];
        const MB_ENTRY*      from = aSystem.FindEntry( c.from_module, c.from_entry );
        const MB_ENTRY*      to = aSystem.FindEntry( c.to_module, c.to_entry );

        for( const MB_PIN_LINK& link : c.EffectivePins( from ) )
        {
            MB_LINK_ROW row;
            row.connection = ci;
            row.type = c.type;
            row.from_module = c.from_module;
            row.from_entry = c.from_entry;
            row.from_pin = link.from_pin;
            row.to_module = c.to_module;
            row.to_entry = c.to_entry;
            row.to_pin = link.to_pin;

            const MB_PIN* a = from ? from->FindPin( link.from_pin ) : nullptr;
            const MB_PIN* b = to ? to->FindPin( link.to_pin ) : nullptr;

            if( !a || !b )
            {
                row.status = MB_LINK_STATUS::MISSING_PIN;
            }
            else
            {
                row.from_net = a->net;
                row.to_net = b->net;
                row.status = MbClassifyLink( a->net, b->net );

                auto it = systemNetOfPin.find( c.from_module + "." + c.from_entry + "." + a->number );

                if( it != systemNetOfPin.end() )
                    row.system_net = it->second;
            }

            rows.push_back( std::move( row ) );
        }
    }

    return rows;
}


std::vector<MB_ERC_ITEM> MbRunErc( const MB_SYSTEM& aSystem, const MB_LIVE* aLive )
{
    std::vector<MB_ERC_ITEM> items;

    auto add = [&]( MB_ERC_CODE aCode, MB_SEVERITY aSeverity, std::string aMessage,
                    const std::string& aConnection, const std::string& aModule,
                    const std::string& aEntry, const std::string& aPin )
    {
        items.push_back( { aCode, aSeverity, std::move( aMessage ), aConnection, aModule, aEntry,
                           aPin } );
    };

    // --- Child boards: missing or stale -------------------------------------------------------
    if( aLive )
    {
        for( const MB_MODULE& module : aSystem.modules )
        {
            auto it = aLive->find( module.name );

            if( it == aLive->end() || !it->second.loaded )
            {
                add( MB_ERC_CODE::MISSING_CHILD, MB_SEVERITY::ERROR,
                     "Board module " + module.name + " cannot read its child board "
                             + module.PcbPath( aSystem.base_directory ).string()
                             + ( it != aLive->end() && !it->second.error.empty()
                                         ? ": " + it->second.error : std::string() ),
                     {}, module.name, {}, {} );
                continue;
            }

            std::vector<MB_ECO_ACTION> changes;
            MB_SYSTEM                  one;
            one.modules.push_back( module );
            MB_LIVE live{ { module.name, it->second } };
            changes = MbPlanImport( one, live );

            if( !changes.empty() )
            {
                std::string detail;

                for( size_t i = 0; i < changes.size() && i < 3; ++i )
                    detail += ( i ? "; " : "" ) + changes[i].Describe();

                if( changes.size() > 3 )
                    detail += "; +" + std::to_string( changes.size() - 3 ) + " more";

                add( MB_ERC_CODE::STALE_CHILD, MB_SEVERITY::WARNING,
                     "Board module " + module.name + " is out of date with its child board ("
                             + std::to_string( changes.size() ) + " change(s): " + detail
                             + "). Run Import Changes.",
                     {}, module.name, {}, {} );
            }
        }
    }

    // --- Connections --------------------------------------------------------------------------
    for( const MB_CONNECTION& c : aSystem.connections )
    {
        const MB_ENTRY* from = aSystem.FindEntry( c.from_module, c.from_entry );
        const MB_ENTRY* to = aSystem.FindEntry( c.to_module, c.to_entry );
        bool            missing = false;

        for( const auto& [module, ref, entry] :
             { std::tuple{ c.from_module, c.from_entry, from }, std::tuple{ c.to_module, c.to_entry, to } } )
        {
            if( !entry )
            {
                missing = true;
                add( MB_ERC_CODE::MISSING_ENTRY, MB_SEVERITY::ERROR,
                     "Connection references " + where( module, ref, {} )
                             + ", which is not a board entry of that module",
                     c.uuid, module, ref, {} );
            }
        }

        if( missing )
            continue;

        const std::string label = MbConnectionTypeLabel( c.type ) + " connection "
                                  + where( c.from_module, c.from_entry, {} ) + " -> "
                                  + where( c.to_module, c.to_entry, {} );

        // Pin count: mating connectors and ribbon cables must have the same pin count.
        if( from->PinCount() != to->PinCount()
            && ( c.type == MB_CONNECTION_TYPE::DIRECT || c.type == MB_CONNECTION_TYPE::CABLE ) )
        {
            add( MB_ERC_CODE::PIN_COUNT_MISMATCH, MB_SEVERITY::ERROR,
                 label + ": " + c.from_entry + " has " + std::to_string( from->PinCount() ) + " pins but "
                         + c.to_entry + " has " + std::to_string( to->PinCount() ),
                 c.uuid, c.from_module, c.from_entry, {} );
        }

        const std::vector<MB_PIN_LINK> links = c.EffectivePins( from );
        std::set<std::string>          mappedFrom, mappedTo;

        for( const MB_PIN_LINK& link : links )
        {
            mappedFrom.insert( link.from_pin );
            mappedTo.insert( link.to_pin );

            const MB_PIN* a = from->FindPin( link.from_pin );
            const MB_PIN* b = to->FindPin( link.to_pin );

            if( !a || !b )
            {
                const bool fromMissing = !a;
                add( MB_ERC_CODE::MISSING_PIN, MB_SEVERITY::ERROR,
                     label + ": pin map uses "
                             + where( fromMissing ? c.from_module : c.to_module,
                                      fromMissing ? c.from_entry : c.to_entry,
                                      fromMissing ? link.from_pin : link.to_pin )
                             + ", which the connector does not have",
                     c.uuid, fromMissing ? c.from_module : c.to_module,
                     fromMissing ? c.from_entry : c.to_entry,
                     fromMissing ? link.from_pin : link.to_pin );
                continue;
            }

            const std::string pair = where( c.from_module, c.from_entry, a->number ) + " (" + show( a->net )
                                     + ") <-> " + where( c.to_module, c.to_entry, b->number ) + " ("
                                     + show( b->net ) + ")";

            switch( MbClassifyLink( a->net, b->net ) )
            {
            case MB_LINK_STATUS::POWER_SHORT:
                add( MB_ERC_CODE::POWER_GROUND_SHORT, MB_SEVERITY::ERROR,
                     "Power shorted to ground across boards: " + pair, c.uuid, c.from_module,
                     c.from_entry, a->number );
                break;

            case MB_LINK_STATUS::RAIL_CONFLICT:
                add( MB_ERC_CODE::POWER_RAIL_CONFLICT, MB_SEVERITY::ERROR,
                     "Two different power rails joined across boards: " + pair, c.uuid,
                     c.from_module, c.from_entry, a->number );
                break;

            case MB_LINK_STATUS::NET_CONFLICT:
                add( MB_ERC_CODE::NET_NAME_CONFLICT, MB_SEVERITY::WARNING,
                     "Different signal names joined across boards: " + pair, c.uuid,
                     c.from_module, c.from_entry, a->number );
                break;

            case MB_LINK_STATUS::UNCONNECTED:
                add( MB_ERC_CODE::UNCONNECTED_MATING_PIN, MB_SEVERITY::WARNING,
                     "Mating pin has a net on one board only: " + pair, c.uuid, c.from_module,
                     c.from_entry, a->number );
                break;

            default:
                break;
            }
        }

        // Pins carrying a net that the explicit map leaves out.
        for( const auto& [module, entry, mapped] :
             { std::tuple{ c.from_module, from, &mappedFrom }, std::tuple{ c.to_module, to, &mappedTo } } )
        {
            for( const MB_PIN& pin : entry->pins )
            {
                if( hasNet( pin.net ) && !mapped->count( pin.number ) )
                {
                    add( MB_ERC_CODE::UNCONNECTED_MATING_PIN, MB_SEVERITY::WARNING,
                         label + ": " + where( module, entry->ref, pin.number ) + " carries "
                                 + show( pin.net ) + " but is not in the pin map",
                         c.uuid, module, entry->ref, pin.number );
                }
            }
        }

        // Reversed pinout: compare how many named signals line up as mapped versus mirrored.
        if( ( c.type == MB_CONNECTION_TYPE::DIRECT || c.type == MB_CONNECTION_TYPE::CABLE )
            && from->PinCount() == to->PinCount() && to->PinCount() >= 2 )
        {
            std::vector<std::string> toOrder;

            for( const MB_PIN& pin : to->pins )
                toOrder.push_back( pin.number );

            std::sort( toOrder.begin(), toOrder.end(), MbPinLess );

            auto mirror = [&]( const std::string& aPin ) -> std::string
            {
                auto it = std::find( toOrder.begin(), toOrder.end(), aPin );

                if( it == toOrder.end() )
                    return {};

                return toOrder[toOrder.size() - 1 - ( it - toOrder.begin() )];
            };

            int straight = 0, reversed = 0, comparable = 0, badStraight = 0;

            for( const MB_PIN_LINK& link : links )
            {
                const MB_PIN* a = from->FindPin( link.from_pin );
                const MB_PIN* b = to->FindPin( link.to_pin );
                const MB_PIN* m = to->FindPin( mirror( link.to_pin ) );

                if( !a || !b || !m || signalKey( a->net ).empty() )
                    continue;

                comparable++;

                if( signalKey( a->net ) == signalKey( b->net ) )
                    straight++;
                else if( !signalKey( b->net ).empty() )
                    badStraight++;

                if( signalKey( a->net ) == signalKey( m->net ) )
                    reversed++;
            }

            if( comparable >= 2 && reversed > straight && reversed * 2 >= comparable
                && badStraight > 0 )
            {
                add( MB_ERC_CODE::REVERSED_PINOUT, MB_SEVERITY::ERROR,
                     label + ": pinout looks reversed (" + std::to_string( straight ) + "/"
                             + std::to_string( comparable ) + " named signals match as mapped, "
                             + std::to_string( reversed ) + "/" + std::to_string( comparable )
                             + " match with pin 1 <-> pin " + toOrder.back() + ")",
                     c.uuid, c.to_module, c.to_entry, {} );
            }
        }
    }

    // Errors first, then by code, keeping discovery order within a code.
    std::stable_sort( items.begin(), items.end(),
                      []( const MB_ERC_ITEM& a, const MB_ERC_ITEM& b )
                      {
                          if( a.severity != b.severity )
                              return a.severity == MB_SEVERITY::ERROR;

                          return static_cast<int>( a.code ) < static_cast<int>( b.code );
                      } );

    return items;
}


// ---------------------------------------------------------------------------------------------
// ECO
// ---------------------------------------------------------------------------------------------

std::string MB_ECO_ACTION::Describe() const
{
    switch( kind )
    {
    case MB_ECO_KIND::ADD_ENTRY:
        return "Add board entry " + entry + " to " + module + " (" + after + ")";

    case MB_ECO_KIND::REMOVE_ENTRY:
        return "Remove board entry " + entry + " from " + module;

    case MB_ECO_KIND::UPDATE_ENTRY:
        return "Update " + module + " " + entry + ( pin.empty() ? "" : "." + pin ) + ": " + before
               + " -> " + after;

    case MB_ECO_KIND::RENAME_NET:
        return "Rename net " + before + " -> " + after + " on board " + module + " (via " + entry
               + "." + pin + ")";

    case MB_ECO_KIND::ASSIGN_NET:
        return "Connect " + module + " " + entry + "." + pin + " to net " + after;
    }

    return {};
}


namespace
{
std::string entrySummary( const MB_ENTRY& aEntry )
{
    return aEntry.footprint + ", " + std::to_string( aEntry.PinCount() ) + " pins";
}
} // namespace


namespace
{
/// Fill MB_ECO_ACTION::affects: every connection that uses the action's connector.
void describeImpact( const MB_SYSTEM& aSystem, std::vector<MB_ECO_ACTION>& aActions )
{
    for( MB_ECO_ACTION& a : aActions )
    {
        std::string text;

        for( const MB_CONNECTION& c : aSystem.connections )
        {
            const bool fromSide = c.from_module == a.module && c.from_entry == a.entry;
            const bool toSide = c.to_module == a.module && c.to_entry == a.entry;

            if( !fromSide && !toSide )
                continue;

            std::string pinNote;

            if( !a.pin.empty() )
            {
                const MB_ENTRY* from = aSystem.FindEntry( c.from_module, c.from_entry );

                for( const MB_PIN_LINK& link : c.EffectivePins( from ) )
                {
                    if( fromSide && link.from_pin == a.pin )
                        pinNote = " pin " + link.from_pin + "->" + link.to_pin;
                    else if( toSide && link.to_pin == a.pin )
                        pinNote = " pin " + link.from_pin + "->" + link.to_pin;
                }
            }

            text += ( text.empty() ? "" : "; " ) + c.from_module + " " + c.from_entry + " <-> "
                    + c.to_module + " " + c.to_entry + " (" + MbConnectionTypeToken( c.type )
                    + pinNote + ")";
        }

        if( !a.IsImport() )
        {
            const MB_MODULE* m = aSystem.FindModule( a.module );

            if( m )
            {
                std::filesystem::path pcb( m->project );
                text += ( text.empty() ? "" : "; " ) + std::string( "writes " )
                        + pcb.replace_extension( ".kicad_pcb" ).generic_string();
            }
        }

        a.affects = text.empty() ? std::string( "no connection" ) : text;
    }
}
} // namespace


std::vector<MB_ECO_ACTION> MbPlanImport( const MB_SYSTEM& aSystem, const MB_LIVE& aLive )
{
    std::vector<MB_ECO_ACTION> actions;

    for( const MB_MODULE& module : aSystem.modules )
    {
        auto it = aLive.find( module.name );

        if( it == aLive.end() || !it->second.loaded )
            continue;

        const std::vector<MB_ENTRY>& live = it->second.entries;

        for( const MB_ENTRY& entry : live )
        {
            const MB_ENTRY* old = module.FindEntry( entry.ref );

            if( !old )
            {
                actions.push_back( { MB_ECO_KIND::ADD_ENTRY, module.name, entry.ref, {}, {},
                                     entrySummary( entry ) } );
                continue;
            }

            if( old->footprint != entry.footprint )
            {
                actions.push_back( { MB_ECO_KIND::UPDATE_ENTRY, module.name, entry.ref, {},
                                     "footprint " + old->footprint,
                                     "footprint " + entry.footprint } );
            }

            if( old->PinCount() != entry.PinCount() )
            {
                actions.push_back( { MB_ECO_KIND::UPDATE_ENTRY, module.name, entry.ref, {},
                                     std::to_string( old->PinCount() ) + " pins",
                                     std::to_string( entry.PinCount() ) + " pins" } );
            }

            for( const MB_PIN& pin : entry.pins )
            {
                const MB_PIN* oldPin = old->FindPin( pin.number );

                if( oldPin && oldPin->net != pin.net )
                {
                    actions.push_back( { MB_ECO_KIND::UPDATE_ENTRY, module.name, entry.ref,
                                         pin.number, "net " + show( oldPin->net ),
                                         "net " + show( pin.net ) } );
                }
            }

            if( std::abs( old->x_mm - entry.x_mm ) > 1e-4 || std::abs( old->y_mm - entry.y_mm ) > 1e-4
                || std::abs( old->rotation_deg - entry.rotation_deg ) > 1e-4
                || old->bottom != entry.bottom )
            {
                char before[96], after[96];
                snprintf( before, sizeof( before ), "at %.2f, %.2f mm %.0f deg %s", old->x_mm,
                          old->y_mm, old->rotation_deg, old->bottom ? "bottom" : "top" );
                snprintf( after, sizeof( after ), "at %.2f, %.2f mm %.0f deg %s", entry.x_mm,
                          entry.y_mm, entry.rotation_deg, entry.bottom ? "bottom" : "top" );
                actions.push_back( { MB_ECO_KIND::UPDATE_ENTRY, module.name, entry.ref, {}, before,
                                     after } );
            }
        }

        for( const MB_ENTRY& old : module.entries )
        {
            if( std::none_of( live.begin(), live.end(),
                              [&]( const MB_ENTRY& e ) { return e.ref == old.ref; } ) )
            {
                actions.push_back( { MB_ECO_KIND::REMOVE_ENTRY, module.name, old.ref, {},
                                     entrySummary( old ), {} } );
            }
        }
    }

    describeImpact( aSystem, actions );
    return actions;
}


int MbApplyImport( MB_SYSTEM& aSystem, const MB_LIVE& aLive,
                   const std::vector<MB_ECO_ACTION>& aActions )
{
    int applied = 0;

    for( const MB_ECO_ACTION& action : aActions )
    {
        if( !action.enabled || !action.IsImport() )
            continue;

        MB_MODULE* module = aSystem.FindModule( action.module );
        auto       it = aLive.find( action.module );

        if( !module || it == aLive.end() )
            continue;

        const auto& live = it->second.entries;
        auto liveEntry = std::find_if( live.begin(), live.end(),
                                       [&]( const MB_ENTRY& e ) { return e.ref == action.entry; } );

        switch( action.kind )
        {
        case MB_ECO_KIND::ADD_ENTRY:
            if( liveEntry != live.end() && !module->FindEntry( action.entry ) )
            {
                module->entries.push_back( *liveEntry );
                applied++;
            }

            break;

        case MB_ECO_KIND::REMOVE_ENTRY:
        {
            auto& entries = module->entries;
            auto  before = entries.size();
            std::erase_if( entries, [&]( const MB_ENTRY& e ) { return e.ref == action.entry; } );
            applied += before != entries.size();
            break;
        }

        case MB_ECO_KIND::UPDATE_ENTRY:
        {
            MB_ENTRY* entry = module->FindEntry( action.entry );

            if( !entry || liveEntry == live.end() )
                break;

            if( action.pin.empty() )
            {
                // Whole-entry change (footprint, pin count, placement): take the live entry.
                *entry = *liveEntry;
            }
            else
            {
                const MB_PIN* livePin = liveEntry->FindPin( action.pin );

                for( MB_PIN& pin : entry->pins )
                {
                    if( livePin && pin.number == action.pin )
                        pin.net = livePin->net;
                }
            }

            applied++;
            break;
        }

        default:
            break;
        }
    }

    // Keep entries in the same order as on the board so the sheet stays stable.
    for( MB_MODULE& module : aSystem.modules )
    {
        std::sort( module.entries.begin(), module.entries.end(),
                   []( const MB_ENTRY& a, const MB_ENTRY& b ) { return MbPinLess( a.ref, b.ref ); } );
    }

    return applied;
}


std::vector<MB_ECO_ACTION> MbPlanUpdateChildren( const MB_SYSTEM& aSystem )
{
    std::vector<MB_ECO_ACTION> actions;
    std::set<std::string>      renamed;   // "module\x1fnet" already scheduled

    auto plan = [&]( const std::string& aModule, const MB_ENTRY& aEntry, const MB_PIN& aPin,
                     const std::string& aTarget )
    {
        if( aPin.net.empty() || leaf( aPin.net ).rfind( "unconnected-(", 0 ) == 0 )
        {
            actions.push_back( { MB_ECO_KIND::ASSIGN_NET, aModule, aEntry.ref, aPin.number,
                                 show( aPin.net ), aTarget } );
        }
        else if( renamed.insert( aModule + '\x1f' + aPin.net ).second )
        {
            actions.push_back( { MB_ECO_KIND::RENAME_NET, aModule, aEntry.ref, aPin.number,
                                 aPin.net, aTarget } );
        }
    };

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

            const bool aNamed = !signalKey( a->net ).empty();
            const bool bNamed = !signalKey( b->net ).empty();

            if( aNamed && !bNamed )
                plan( c.to_module, *to, *b, leaf( a->net ) );
            else if( bNamed && !aNamed )
                plan( c.from_module, *from, *a, leaf( b->net ) );
        }
    }

    describeImpact( aSystem, actions );
    return actions;
}
