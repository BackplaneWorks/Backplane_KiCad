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
 * This program is distributed in the hope that it will be useful, but
 * WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
 * General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include <algorithm>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include <api/api_handler_pcb.h>
#include <board.h>
#include <board_commit.h>
#include <fmt.h>
#include <footprint.h>
#include <pcb_group.h>
#include <string_utils.h>
#include <tools/multichannel_tool.h>
#include <zone.h>

using namespace kiapi::common::commands;
using namespace kiapi::backplane;

namespace
{

wxString normalizeSheetPath( wxString aPath )
{
    aPath.Trim( true ).Trim( false );

    while( aPath.StartsWith( wxS( "/" ) ) )
        aPath.Remove( 0, 1 );

    while( aPath.EndsWith( wxS( "/" ) ) )
        aPath.RemoveLast();

    return aPath;
}


wxString leafSheetName( const wxString& aPath )
{
    wxString norm = normalizeSheetPath( aPath );
    int      slash = norm.Find( wxT( '/' ), true );

    if( slash == wxNOT_FOUND )
        return norm;

    return norm.Mid( static_cast<size_t>( slash ) + 1 );
}


wxString channelDisplayName( const RULE_AREA& aArea )
{
    if( aArea.m_zone && !aArea.m_ruleName.IsEmpty() )
        return aArea.m_ruleName;

    switch( aArea.m_sourceType )
    {
    case PLACEMENT_SOURCE_T::SHEETNAME:       return aArea.m_sheetPath;
    case PLACEMENT_SOURCE_T::GROUP_PLACEMENT: return aArea.m_groupName;
    case PLACEMENT_SOURCE_T::COMPONENT_CLASS: return aArea.m_componentClass;
    case PLACEMENT_SOURCE_T::DESIGN_BLOCK:    return aArea.m_ruleName;
    }

    return aArea.m_ruleName;
}


wxString placementSourceString( const RULE_AREA& aArea )
{
    switch( aArea.m_sourceType )
    {
    case PLACEMENT_SOURCE_T::SHEETNAME:       return aArea.m_sheetPath;
    case PLACEMENT_SOURCE_T::GROUP_PLACEMENT: return aArea.m_groupName;
    case PLACEMENT_SOURCE_T::COMPONENT_CLASS: return aArea.m_componentClass;
    case PLACEMENT_SOURCE_T::DESIGN_BLOCK:    return aArea.m_ruleName;
    }

    return wxEmptyString;
}


ReplicateChannelKind kindForPotentialArea( const RULE_AREA& aArea )
{
    switch( aArea.m_sourceType )
    {
    case PLACEMENT_SOURCE_T::SHEETNAME:       return ReplicateChannelKind::RCK_SHEET;
    case PLACEMENT_SOURCE_T::GROUP_PLACEMENT: return ReplicateChannelKind::RCK_GROUP;
    case PLACEMENT_SOURCE_T::COMPONENT_CLASS: return ReplicateChannelKind::RCK_COMPONENT_CLASS;
    case PLACEMENT_SOURCE_T::DESIGN_BLOCK:    return ReplicateChannelKind::RCK_AUTO;
    }

    return ReplicateChannelKind::RCK_AUTO;
}


PCB_GROUP* findGroupByName( const BOARD* aBoard, const wxString& aName )
{
    PCB_GROUP* found = nullptr;

    for( PCB_GROUP* group : aBoard->Groups() )
    {
        if( group->GetName() != aName )
            continue;

        if( found )
            return nullptr;

        found = group;
    }

    return found;
}


struct RESOLVED_CHANNEL
{
    RULE_AREA            m_area;
    ReplicateChannelKind m_kind = ReplicateChannelKind::RCK_AUTO;
    std::string          m_requestedName;
    bool                 m_isScratchZone = false;
};


std::string formatAvailableChannels( const std::vector<RULE_AREA>& aExisting,
                                     const std::vector<RULE_AREA>& aPotential )
{
    std::vector<std::string> items;

    for( const RULE_AREA& ra : aExisting )
        items.push_back( fmt::format( "rule_area:{}", ra.m_ruleName.ToStdString() ) );

    for( const RULE_AREA& ra : aPotential )
    {
        if( ra.m_sourceType == PLACEMENT_SOURCE_T::SHEETNAME && ra.m_sheetPath == wxS( "/" ) )
            continue;

        const char* tag = "sheet";

        if( ra.m_sourceType == PLACEMENT_SOURCE_T::GROUP_PLACEMENT )
            tag = "group";
        else if( ra.m_sourceType == PLACEMENT_SOURCE_T::COMPONENT_CLASS )
            tag = "class";

        items.push_back( fmt::format( "{}:{}", tag, channelDisplayName( ra ).ToStdString() ) );
    }

    if( items.empty() )
        return "(none)";

    std::string out;
    const size_t limit = std::min<size_t>( items.size(), 12 );

    for( size_t i = 0; i < limit; ++i )
    {
        if( i > 0 )
            out += ", ";

        out += items[i];
    }

    if( items.size() > limit )
        out += fmt::format( ", ... (+{} more)", items.size() - limit );

    return out;
}


tl::expected<RESOLVED_CHANNEL, std::string> resolveChannel(
        const BOARD* aBoard, const std::string& aNameUtf8, ReplicateChannelKind aRequestedKind,
        const std::vector<RULE_AREA>& aExisting, const std::vector<RULE_AREA>& aPotential )
{
    const wxString name = wxString::FromUTF8( aNameUtf8 );
    const wxString normName = normalizeSheetPath( name );

    auto checkUnique =
            [&]( const std::vector<const RULE_AREA*>& aMatches, const char* aKindLabel )
                    -> tl::expected<const RULE_AREA*, std::string>
            {
                if( aMatches.size() == 1 )
                    return aMatches.front();

                std::string names;

                for( size_t i = 0; i < aMatches.size(); ++i )
                {
                    if( i > 0 )
                        names += ", ";

                    names += channelDisplayName( *aMatches[i] ).ToStdString();
                }

                return tl::unexpected(
                        fmt::format( "ambiguous {} '{}'; matches: {}", aKindLabel, aNameUtf8, names ) );
            };

    // 1. Existing placement Rule Areas
    if( aRequestedKind == ReplicateChannelKind::RCK_AUTO
        || aRequestedKind == ReplicateChannelKind::RCK_RULE_AREA )
    {
        std::vector<const RULE_AREA*> byUuid;
        std::vector<const RULE_AREA*> byZoneName;
        std::vector<const RULE_AREA*> bySource;
        std::vector<const RULE_AREA*> byLeaf;

        for( const RULE_AREA& ra : aExisting )
        {
            if( !ra.m_zone )
                continue;

            if( ra.m_zone->m_Uuid.AsString() == name )
                byUuid.push_back( &ra );

            if( ra.m_ruleName == name )
                byZoneName.push_back( &ra );

            wxString src = ra.m_zone->GetPlacementAreaSource();

            if( src == name || ( !normName.IsEmpty() && normalizeSheetPath( src ) == normName ) )
                bySource.push_back( &ra );

            if( ra.m_sourceType == PLACEMENT_SOURCE_T::SHEETNAME && !normName.IsEmpty()
                && leafSheetName( ra.m_sheetPath ) == normName )
            {
                byLeaf.push_back( &ra );
            }
        }

        const std::vector<const RULE_AREA*>* best = nullptr;

        if( !byUuid.empty() )
            best = &byUuid;
        else if( !byZoneName.empty() )
            best = &byZoneName;
        else if( !bySource.empty() )
            best = &bySource;
        else if( !byLeaf.empty() )
            best = &byLeaf;

        if( best )
        {
            auto picked = checkUnique( *best, "rule area" );

            if( !picked )
                return tl::unexpected( picked.error() );

            RESOLVED_CHANNEL res;
            res.m_area = **picked;
            res.m_kind = ReplicateChannelKind::RCK_RULE_AREA;
            res.m_requestedName = aNameUtf8;
            res.m_isScratchZone = false;
            return res;
        }
    }

    // 2. Hierarchical sheets
    if( aRequestedKind == ReplicateChannelKind::RCK_AUTO
        || aRequestedKind == ReplicateChannelKind::RCK_SHEET )
    {
        std::vector<const RULE_AREA*> byExact;
        std::vector<const RULE_AREA*> byLeaf;

        for( const RULE_AREA& ra : aPotential )
        {
            if( ra.m_sourceType != PLACEMENT_SOURCE_T::SHEETNAME )
                continue;

            if( ra.m_sheetPath == name )
            {
                byExact.push_back( &ra );
                continue;
            }

            if( !normName.IsEmpty() )
            {
                if( normalizeSheetPath( ra.m_sheetPath ) == normName )
                    byExact.push_back( &ra );
                else if( leafSheetName( ra.m_sheetPath ) == normName )
                    byLeaf.push_back( &ra );
            }
        }

        const std::vector<const RULE_AREA*>* best = !byExact.empty() ? &byExact : ( !byLeaf.empty() ? &byLeaf : nullptr );

        if( best )
        {
            auto picked = checkUnique( *best, "sheet" );

            if( !picked )
                return tl::unexpected( picked.error() );

            RESOLVED_CHANNEL res;
            res.m_area = **picked;
            res.m_area.m_ruleName = res.m_area.m_sheetPath;
            res.m_kind = ReplicateChannelKind::RCK_SHEET;
            res.m_requestedName = aNameUtf8;
            res.m_isScratchZone = true;
            return res;
        }
    }

    // 3. Named PCB_GROUP
    if( aRequestedKind == ReplicateChannelKind::RCK_AUTO
        || aRequestedKind == ReplicateChannelKind::RCK_GROUP )
    {
        std::vector<const RULE_AREA*> byGroup;

        for( const RULE_AREA& ra : aPotential )
        {
            if( ra.m_sourceType == PLACEMENT_SOURCE_T::GROUP_PLACEMENT && ra.m_groupName == name )
                byGroup.push_back( &ra );
        }

        if( !byGroup.empty() )
        {
            auto picked = checkUnique( byGroup, "group" );

            if( !picked )
                return tl::unexpected( picked.error() );

            RESOLVED_CHANNEL res;
            res.m_area = **picked;
            res.m_area.m_ruleName = res.m_area.m_groupName;
            res.m_area.m_group = findGroupByName( aBoard, res.m_area.m_groupName );
            res.m_kind = ReplicateChannelKind::RCK_GROUP;
            res.m_requestedName = aNameUtf8;
            res.m_isScratchZone = true;
            return res;
        }
    }

    // 4. Component class
    if( aRequestedKind == ReplicateChannelKind::RCK_AUTO
        || aRequestedKind == ReplicateChannelKind::RCK_COMPONENT_CLASS )
    {
        std::vector<const RULE_AREA*> byClass;

        for( const RULE_AREA& ra : aPotential )
        {
            if( ra.m_sourceType == PLACEMENT_SOURCE_T::COMPONENT_CLASS && ra.m_componentClass == name )
                byClass.push_back( &ra );
        }

        if( !byClass.empty() )
        {
            auto picked = checkUnique( byClass, "component class" );

            if( !picked )
                return tl::unexpected( picked.error() );

            RESOLVED_CHANNEL res;
            res.m_area = **picked;
            res.m_area.m_ruleName = res.m_area.m_componentClass;
            res.m_kind = ReplicateChannelKind::RCK_COMPONENT_CLASS;
            res.m_requestedName = aNameUtf8;
            res.m_isScratchZone = true;
            return res;
        }
    }

    return tl::unexpected( fmt::format( "channel '{}' not found (available: {})",
                                        aNameUtf8, formatAvailableChannels( aExisting, aPotential ) ) );
}


bool setsDisjoint( const std::set<FOOTPRINT*>& aA, const std::set<FOOTPRINT*>& aB )
{
    for( FOOTPRINT* fp : aA )
    {
        if( aB.count( fp ) )
            return false;
    }

    return true;
}


SHAPE_LINE_CHAIN ensureValidOutline( SHAPE_LINE_CHAIN aOutline, const std::set<FOOTPRINT*>& aComponents )
{
    if( aOutline.PointCount() >= 3 )
        return aOutline;

    BOX2I bb;
    bool  first = true;

    for( FOOTPRINT* fp : aComponents )
    {
        BOX2I fpBox = fp->GetBoundingBox( false );

        if( first )
        {
            bb = fpBox;
            first = false;
        }
        else
        {
            bb.Merge( fpBox );
        }
    }

    bb.Inflate( 100000 );

    if( bb.GetWidth() <= 0 )
        bb.SetWidth( 200000 );

    if( bb.GetHeight() <= 0 )
        bb.SetHeight( 200000 );

    SHAPE_LINE_CHAIN rect;
    rect.Append( bb.GetOrigin() );
    rect.Append( VECTOR2I( bb.GetRight(), bb.GetTop() ) );
    rect.Append( bb.GetEnd() );
    rect.Append( VECTOR2I( bb.GetLeft(), bb.GetBottom() ) );
    rect.SetClosed( true );
    return rect;
}


void snapshotCommitIds( const COMMIT& aCommit, std::unordered_set<KIID>& aAdded,
                        std::unordered_set<KIID>& aModified, std::unordered_set<KIID>& aRemoved )
{
    aAdded.clear();
    aModified.clear();
    aRemoved.clear();

    for( const auto& [item, change] : aCommit.StagedItems() )
    {
        if( !item )
            continue;

        const CHANGE_TYPE kind = static_cast<CHANGE_TYPE>( change & CHT_TYPE );

        if( kind == CHT_ADD )
            aAdded.insert( item->m_Uuid );
        else if( kind == CHT_MODIFY )
            aModified.insert( item->m_Uuid );
        else if( kind == CHT_REMOVE )
            aRemoved.insert( item->m_Uuid );
    }
}

} // namespace


HANDLER_RESULT<ReplicateLayoutResponse> API_HANDLER_PCB::handleReplicateLayout(
        const HANDLER_CONTEXT<ReplicateLayout>& aCtx )
{
    auto badRequest =
            []( const std::string& aMessage )
            {
                ApiResponseStatus e;
                e.set_status( ApiStatusCode::AS_BAD_REQUEST );
                e.set_error_message( aMessage );
                return tl::unexpected( e );
            };

    if( !aCtx.Request.has_board() )
        return badRequest( "ReplicateLayout needs `board` (the board's DocumentSpecifier)" );

    if( aCtx.Request.source().empty() )
        return badRequest( "ReplicateLayout needs a non-empty `source` channel" );

    if( std::optional<ApiResponseStatus> busy = checkForBusy() )
        return tl::unexpected( *busy );

    HANDLER_RESULT<bool> documentValidation = validateDocument( aCtx.Request.board() );

    if( !documentValidation )
        return tl::unexpected( documentValidation.error() );

    const bool copyPlacement = aCtx.Request.has_copy_placement() ? aCtx.Request.copy_placement() : true;
    const bool copyTracks = aCtx.Request.has_copy_tracks() ? aCtx.Request.copy_tracks() : true;
    const bool copyZones = aCtx.Request.has_copy_zones() ? aCtx.Request.copy_zones() : true;
    const bool copyDrawings = aCtx.Request.has_copy_drawings() ? aCtx.Request.copy_drawings() : true;
    const bool includeLocked = aCtx.Request.has_include_locked() ? aCtx.Request.include_locked() : true;
    const bool dryRun = aCtx.Request.dry_run();
    const bool linkAreas = aCtx.Request.link_areas();
    const bool createRuleAreas = aCtx.Request.create_rule_areas() || linkAreas;

    if( !dryRun && !copyPlacement && !copyTracks && !copyZones && !copyDrawings )
    {
        return badRequest( "at least one of copy_placement, copy_tracks, copy_zones, or copy_drawings must be true" );
    }

    // Own any synthetic placement zones created for sheet/group/component-class channels.
    // Declared before mtTool so mtTool is destroyed first (no dangling raw pointers).
    std::vector<std::unique_ptr<ZONE>> scratchZones;

    MULTICHANNEL_TOOL mtTool;
    mtTool.AttachToolManager( toolManager() );

    mtTool.FindExistingRuleAreas();
    std::vector<RULE_AREA> existingAreas = mtTool.GetData()->m_areas;

    mtTool.GeneratePotentialRuleAreas();
    std::vector<RULE_AREA> potentialAreas = mtTool.GetData()->m_areas;

    auto resolvedSource = resolveChannel( board(), aCtx.Request.source(), aCtx.Request.source_kind(),
                                          existingAreas, potentialAreas );

    if( !resolvedSource )
        return badRequest( resolvedSource.error() );

    if( resolvedSource->m_area.m_components.empty() )
    {
        return badRequest( fmt::format( "source channel '{}' contains no footprints",
                                        aCtx.Request.source() ) );
    }

    // Resolve optional anchor footprint inside the source channel.
    KIID anchorUuid = niluuid;

    if( aCtx.Request.has_anchor_id() && !aCtx.Request.anchor_id().value().empty() )
    {
        KIID wanted( aCtx.Request.anchor_id().value() );

        if( wanted == niluuid )
            return badRequest( fmt::format( "invalid anchor_id '{}'", aCtx.Request.anchor_id().value() ) );

        FOOTPRINT* anchorFp = nullptr;

        for( FOOTPRINT* fp : resolvedSource->m_area.m_components )
        {
            if( fp->m_Uuid == wanted )
            {
                anchorFp = fp;
                break;
            }
        }

        if( !anchorFp )
        {
            return badRequest( fmt::format( "anchor_id '{}' is not a footprint in source channel '{}'",
                                            aCtx.Request.anchor_id().value(), aCtx.Request.source() ) );
        }

        if( !aCtx.Request.anchor_reference().empty()
            && anchorFp->GetReferenceAsString().ToStdString() != aCtx.Request.anchor_reference() )
        {
            return badRequest( fmt::format( "anchor_id '{}' (ref '{}') disagrees with anchor_reference '{}'",
                                            aCtx.Request.anchor_id().value(),
                                            anchorFp->GetReferenceAsString().ToStdString(),
                                            aCtx.Request.anchor_reference() ) );
        }

        anchorUuid = anchorFp->m_Uuid;
    }
    else if( !aCtx.Request.anchor_reference().empty() )
    {
        const wxString wantedRef = wxString::FromUTF8( aCtx.Request.anchor_reference() );
        FOOTPRINT*     anchorFp = nullptr;

        for( FOOTPRINT* fp : resolvedSource->m_area.m_components )
        {
            if( fp->GetReference() == wantedRef )
            {
                anchorFp = fp;
                break;
            }
        }

        if( !anchorFp )
        {
            return badRequest( fmt::format( "anchor_reference '{}' is not in source channel '{}'",
                                            aCtx.Request.anchor_reference(), aCtx.Request.source() ) );
        }

        anchorUuid = anchorFp->m_Uuid;
    }

    struct TARGET_SPEC
    {
        RESOLVED_CHANNEL         m_channel;
        std::optional<VECTOR2I>  m_explicitOffset;
        std::optional<EDA_ANGLE> m_explicitRotation;
    };

    std::vector<TARGET_SPEC> targetSpecs;

    if( aCtx.Request.targets_size() > 0 )
    {
        std::set<std::set<FOOTPRINT*>> seenComponentSets;
        std::set<const ZONE*>          seenZones;

        for( const ReplicateTarget& reqTarget : aCtx.Request.targets() )
        {
            if( reqTarget.name().empty() )
                return badRequest( "ReplicateTarget.name must not be empty" );

            auto resolved = resolveChannel( board(), reqTarget.name(), reqTarget.kind(),
                                            existingAreas, potentialAreas );

            if( !resolved )
                return badRequest( resolved.error() );

            if( resolved->m_area.m_zone && !seenZones.insert( resolved->m_area.m_zone ).second )
                return badRequest( fmt::format( "duplicate target '{}'", reqTarget.name() ) );

            if( !resolved->m_area.m_components.empty()
                && !seenComponentSets.insert( resolved->m_area.m_components ).second )
            {
                return badRequest( fmt::format( "duplicate target '{}'", reqTarget.name() ) );
            }

            TARGET_SPEC spec;
            spec.m_channel = std::move( *resolved );

            if( reqTarget.has_offset() )
            {
                spec.m_explicitOffset = VECTOR2I( static_cast<int>( reqTarget.offset().x_nm() ),
                                                  static_cast<int>( reqTarget.offset().y_nm() ) );
            }

            if( reqTarget.has_rotation() )
                spec.m_explicitRotation = EDA_ANGLE( reqTarget.rotation().value_degrees(), DEGREES_T );

            targetSpecs.push_back( std::move( spec ) );
        }
    }
    else
    {
        // Auto-discover compatible channels of the same kind as the source.
        if( resolvedSource->m_kind == ReplicateChannelKind::RCK_RULE_AREA )
        {
            for( const RULE_AREA& ra : existingAreas )
            {
                if( ra.m_zone == resolvedSource->m_area.m_zone )
                    continue;

                TARGET_SPEC spec;
                spec.m_channel.m_area = ra;
                spec.m_channel.m_kind = ReplicateChannelKind::RCK_RULE_AREA;
                spec.m_channel.m_requestedName = ra.m_ruleName.ToStdString();
                spec.m_channel.m_isScratchZone = false;
                targetSpecs.push_back( std::move( spec ) );
            }
        }
        else
        {
            for( const RULE_AREA& ra : potentialAreas )
            {
                if( ra.m_sourceType != resolvedSource->m_area.m_sourceType )
                    continue;

                if( ra.m_sourceType == PLACEMENT_SOURCE_T::SHEETNAME && ra.m_sheetPath == wxS( "/" ) )
                    continue;

                if( ra.m_components.size() != resolvedSource->m_area.m_components.size() )
                    continue;

                if( !setsDisjoint( ra.m_components, resolvedSource->m_area.m_components ) )
                    continue;

                TARGET_SPEC spec;
                spec.m_channel.m_area = ra;
                spec.m_channel.m_area.m_ruleName = channelDisplayName( ra );
                spec.m_channel.m_kind = kindForPotentialArea( ra );
                spec.m_channel.m_requestedName = spec.m_channel.m_area.m_ruleName.ToStdString();
                spec.m_channel.m_isScratchZone = true;

                if( ra.m_sourceType == PLACEMENT_SOURCE_T::GROUP_PLACEMENT )
                    spec.m_channel.m_area.m_group = findGroupByName( board(), ra.m_groupName );

                targetSpecs.push_back( std::move( spec ) );
            }
        }

        std::sort( targetSpecs.begin(), targetSpecs.end(),
                   []( const TARGET_SPEC& aLhs, const TARGET_SPEC& aRhs )
                   {
                       return StrNumCmp( wxString::FromUTF8( aLhs.m_channel.m_requestedName ),
                                         wxString::FromUTF8( aRhs.m_channel.m_requestedName ) ) < 0;
                   } );
    }

    auto ensureZone =
            [&]( RESOLVED_CHANNEL& aChannel )
            {
                if( aChannel.m_area.m_zone )
                    return;

                SHAPE_LINE_CHAIN outline = ensureValidOutline( mtTool.BuildChannelOutline( aChannel.m_area, 100000 ),
                                                               aChannel.m_area.m_components );
                std::unique_ptr<ZONE> zone = std::make_unique<ZONE>( board() );
                MULTICHANNEL_TOOL::ConfigurePlacementAreaZone( zone.get(), outline, /*aAllLayers=*/true );

                wxString srcStr = placementSourceString( aChannel.m_area );
                zone->SetPlacementAreaSourceType( aChannel.m_area.m_sourceType );
                zone->SetPlacementAreaSource( srcStr );
                zone->SetZoneName( wxString::Format( wxT( "auto-placement-area-%s" ), srcStr ) );

                aChannel.m_area.m_zone = zone.get();
                aChannel.m_area.m_center = outline.Centre();
                aChannel.m_isScratchZone = true;
                scratchZones.push_back( std::move( zone ) );
            };

    ensureZone( *resolvedSource );

    for( TARGET_SPEC& spec : targetSpecs )
        ensureZone( spec.m_channel );

    REPEAT_LAYOUT_OPTIONS opts;
    opts.m_copyPlacement = copyPlacement;
    opts.m_copyRouting = copyTracks;
    opts.m_connectedRoutingOnly = aCtx.Request.connected_routing_only();
    opts.m_copyOtherItems = copyZones || copyDrawings;
    opts.m_groupItems = aCtx.Request.group_items();
    opts.m_includeLockedItems = includeLocked;
    opts.m_anchor = anchorUuid;

    // Populate mtTool.GetData()->m_areas with source + all targets BEFORE resolving topology so
    // global-rail detection sees every channel consistently (matching KiCad's Repeat Layout).
    RULE_AREAS_DATA* data = mtTool.GetData();
    data->m_areas.clear();
    data->m_compatMap.clear();
    data->m_options = opts;
    data->m_areas.reserve( 1 + targetSpecs.size() );
    data->m_areas.push_back( resolvedSource->m_area );

    for( const TARGET_SPEC& spec : targetSpecs )
        data->m_areas.push_back( spec.m_channel.m_area );

    RULE_AREA* refArea = &data->m_areas[0];
    data->m_refRA = refArea;

    ReplicateLayoutResponse response;
    response.set_source( aCtx.Request.source() );
    response.set_resolved_source_kind( resolvedSource->m_kind );
    response.set_dry_run( dryRun );

    if( targetSpecs.empty() )
    {
        response.set_all_succeeded( false );
        response.set_succeeded_count( 0 );
        response.set_failed_count( 0 );
        return response;
    }

    if( copyTracks && !dryRun )
        board()->BuildConnectivity();

    struct TARGET_RUN
    {
        RULE_AREA*              m_area = nullptr;
        ReplicateTargetResult*  m_out = nullptr;
        REPLICATE_EXTRA_OPTIONS m_extra;
        bool                    m_isScratchZone = false;
    };

    std::vector<TARGET_RUN> runs;
    runs.reserve( targetSpecs.size() );

    int succeededCount = 0;
    int failedCount = 0;

    for( size_t i = 0; i < targetSpecs.size(); ++i )
    {
        RULE_AREA*             targetArea = &data->m_areas[i + 1];
        RULE_AREA_COMPAT_DATA& compat = data->m_compatMap[targetArea];

        ReplicateTargetResult* out = response.add_results();
        out->set_target( targetSpecs[i].m_channel.m_requestedName );
        out->set_resolved_kind( targetSpecs[i].m_channel.m_kind );

        TARGET_RUN run;
        run.m_area = targetArea;
        run.m_out = out;
        run.m_isScratchZone = targetSpecs[i].m_channel.m_isScratchZone;
        run.m_extra.m_copyZones = copyZones;
        run.m_extra.m_copyDrawings = copyDrawings;
        run.m_extra.m_explicitOffset = targetSpecs[i].m_explicitOffset;
        run.m_extra.m_explicitRotation = targetSpecs[i].m_explicitRotation;

        bool matched = mtTool.ResolveConnectionTopology( refArea, targetArea, compat );
        out->set_ok( matched );

        if( !matched )
        {
            out->set_error_message( compat.m_errorMsg.ToStdString() );

            for( const wxString& reason : compat.m_mismatchReasons )
                out->add_mismatch_reasons( reason.ToStdString() );

            failedCount++;
            runs.push_back( std::move( run ) );
            continue;
        }

        succeededCount++;

        VECTOR2I  disp;
        EDA_ANGLE rot;
        MULTICHANNEL_TOOL::ComputeRepeatTransform( refArea, targetArea, opts.m_anchor,
                                                   compat.m_matchingComponents, &run.m_extra, disp, rot );

        out->mutable_displacement()->set_x_nm( disp.x );
        out->mutable_displacement()->set_y_nm( disp.y );
        out->mutable_rotation()->set_value_degrees( rot.AsDegrees() );

        // Emit matched component pairs sorted deterministically by source reference.
        std::vector<std::pair<FOOTPRINT*, FOOTPRINT*>> pairs( compat.m_matchingComponents.begin(),
                                                              compat.m_matchingComponents.end() );
        std::sort( pairs.begin(), pairs.end(),
                   []( const auto& aA, const auto& aB )
                   {
                       if( int cmp = StrNumCmp( aA.first->GetReference(), aB.first->GetReference() ) )
                           return cmp < 0;

                       return aA.first->m_Uuid < aB.first->m_Uuid;
                   } );

        for( const auto& [refFp, targetFp] : pairs )
        {
            ReplicateComponentPair* pair = out->add_matched_components();
            pair->set_source_reference( refFp->GetReferenceAsString().ToStdString() );
            pair->mutable_source_id()->set_value( refFp->m_Uuid.AsStdString() );
            pair->set_target_reference( targetFp->GetReferenceAsString().ToStdString() );
            pair->mutable_target_id()->set_value( targetFp->m_Uuid.AsStdString() );
        }

        runs.push_back( std::move( run ) );
    }

    auto releaseScratchZone =
            [&]( ZONE* aZone ) -> ZONE*
            {
                for( auto it = scratchZones.begin(); it != scratchZones.end(); ++it )
                {
                    if( it->get() == aZone )
                    {
                        ZONE* raw = it->release();
                        scratchZones.erase( it );
                        return raw;
                    }
                }

                return nullptr;
            };

    if( !dryRun && succeededCount > 0 )
    {
        const bool    hadOpenCommit = m_activeClients.count( aCtx.ClientName ) > 0;
        BOARD_COMMIT* commit = static_cast<BOARD_COMMIT*>( getCurrentCommit( aCtx.ClientName ) );

        std::vector<RULE_AREA*> succeededTargetAreas;

        for( TARGET_RUN& run : runs )
        {
            RULE_AREA_COMPAT_DATA& compat = data->m_compatMap[run.m_area];

            if( !compat.m_isOk )
                continue;

            std::unordered_set<KIID> beforeAdded;
            std::unordered_set<KIID> beforeModified;
            std::unordered_set<KIID> beforeRemoved;
            snapshotCommitIds( *commit, beforeAdded, beforeModified, beforeRemoved );

            VECTOR2I  actualDisp;
            EDA_ANGLE actualRot;
            run.m_extra.m_outDisplacement = &actualDisp;
            run.m_extra.m_outRotation = &actualRot;

            mtTool.CopyRuleAreaContents( refArea, run.m_area, commit, opts, compat, &run.m_extra );

            run.m_out->mutable_displacement()->set_x_nm( actualDisp.x );
            run.m_out->mutable_displacement()->set_y_nm( actualDisp.y );
            run.m_out->mutable_rotation()->set_value_degrees( actualRot.AsDegrees() );

            if( createRuleAreas && run.m_isScratchZone )
            {
                if( ZONE* owned = releaseScratchZone( run.m_area->m_zone ) )
                {
                    commit->Add( owned );
                    compat.m_groupableItems.insert( owned );
                }
            }

            if( opts.m_groupItems )
                mtTool.GroupReplicatedItems( *commit, run.m_area, compat );

            succeededTargetAreas.push_back( run.m_area );

            // Record per-target item deltas from the commit and compat data.
            int32_t footprintsMoved = 0;
            int32_t tracksCreated = 0;
            int32_t zonesCreated = 0;
            int32_t drawingsCreated = 0;
            int32_t itemsRemoved = 0;

            std::unordered_set<KIID> seenModified;

            for( BOARD_ITEM* item : compat.m_affectedItems )
            {
                if( item && item->Type() == PCB_FOOTPRINT_T )
                {
                    footprintsMoved++;

                    if( seenModified.insert( item->m_Uuid ).second )
                        run.m_out->add_modified_ids()->set_value( item->m_Uuid.AsStdString() );
                }
            }

            for( const auto& [item, change] : commit->StagedItems() )
            {
                if( !item )
                    continue;

                const CHANGE_TYPE kind = static_cast<CHANGE_TYPE>( change & CHT_TYPE );

                if( kind == CHT_ADD && !beforeAdded.count( item->m_Uuid ) )
                {
                    run.m_out->add_created_ids()->set_value( item->m_Uuid.AsStdString() );

                    switch( item->Type() )
                    {
                    case PCB_TRACE_T:
                    case PCB_ARC_T:
                    case PCB_VIA_T:
                        tracksCreated++;
                        break;

                    case PCB_ZONE_T:
                        if( !static_cast<const ZONE*>( item )->GetPlacementAreaEnabled() )
                            zonesCreated++;
                        break;

                    case PCB_SHAPE_T:
                    case PCB_TEXT_T:
                    case PCB_TEXTBOX_T:
                    case PCB_TABLE_T:
                    case PCB_DIMENSION_T:
                    case PCB_REFERENCE_IMAGE_T:
                        drawingsCreated++;
                        break;

                    default:
                        break;
                    }
                }
                else if( kind == CHT_MODIFY && !beforeModified.count( item->m_Uuid ) )
                {
                    if( seenModified.insert( item->m_Uuid ).second )
                        run.m_out->add_modified_ids()->set_value( item->m_Uuid.AsStdString() );
                }
                else if( kind == CHT_REMOVE && !beforeRemoved.count( item->m_Uuid ) )
                {
                    itemsRemoved++;
                    run.m_out->add_removed_ids()->set_value( item->m_Uuid.AsStdString() );
                }
            }

            run.m_out->set_footprints_moved( footprintsMoved );
            run.m_out->set_tracks_created( tracksCreated );
            run.m_out->set_zones_created( zonesCreated );
            run.m_out->set_drawings_created( drawingsCreated );
            run.m_out->set_items_removed( itemsRemoved );
        }

        if( createRuleAreas && resolvedSource->m_isScratchZone )
        {
            if( ZONE* owned = releaseScratchZone( refArea->m_zone ) )
                commit->Add( owned );
        }

        if( linkAreas && !succeededTargetAreas.empty() )
            mtTool.LinkAreas( *commit, refArea->m_zone, succeededTargetAreas );

        if( !hadOpenCommit )
        {
            if( !commit->Empty() )
                pushCurrentCommit( aCtx.ClientName, _( "Replicate layout via API" ) );
            else
                m_commits.erase( aCtx.ClientName );
        }
    }

    response.set_succeeded_count( succeededCount );
    response.set_failed_count( failedCount );
    response.set_all_succeeded( succeededCount > 0 && failedCount == 0 );

    // Clear raw ZONE pointers before scratchZones cleans up any remaining scratch zones.
    data->m_areas.clear();
    data->m_compatMap.clear();
    data->m_refRA = nullptr;

    return response;
}
