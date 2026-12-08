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

#include <multiboard/mb_assembly_solver.h>

#include <json_common.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <set>

namespace MULTIBOARD
{

namespace
{

constexpr double DEG_TO_RAD = 3.14159265358979323846 / 180.0;
constexpr double RAD_TO_DEG = 180.0 / 3.14159265358979323846;

struct AABB_3D
{
    std::array<double, 3> mn{ 1e30, 1e30, 1e30 };
    std::array<double, 3> mx{ -1e30, -1e30, -1e30 };

    void Expand( const std::array<double, 3>& p )
    {
        for( int k = 0; k < 3; ++k )
        {
            mn[k] = std::min( mn[k], p[k] );
            mx[k] = std::max( mx[k], p[k] );
        }
    }
};

AABB_3D TransformBox( const std::array<double, 3>& aMin, const std::array<double, 3>& aMax,
                      const MB_TRANSFORM_3D& aXform )
{
    AABB_3D out;
    for( int mask = 0; mask < 8; ++mask )
    {
        std::array<double, 3> corner{ ( mask & 1 ) ? aMax[0] : aMin[0],
                                      ( mask & 2 ) ? aMax[1] : aMin[1],
                                      ( mask & 4 ) ? aMax[2] : aMin[2] };
        out.Expand( TransformPoint( corner, aXform ) );
    }
    return out;
}

std::array<double, 3> ComposeEulerXYZ( const std::array<double, 3>& aParentDeg,
                                       const std::array<double, 3>& aChildDeg )
{
    auto colX = RotatePointXYZ( RotatePointXYZ( { 1, 0, 0 }, aChildDeg ), aParentDeg );
    auto colY = RotatePointXYZ( RotatePointXYZ( { 0, 1, 0 }, aChildDeg ), aParentDeg );
    auto colZ = RotatePointXYZ( RotatePointXYZ( { 0, 0, 1 }, aChildDeg ), aParentDeg );

    const double cy = std::hypot( colX[0], colX[1] );
    if( cy < 1e-10 )
    {
        return { std::atan2( -colZ[1], colY[1] ) * RAD_TO_DEG,
                 std::atan2( -colX[2], cy ) * RAD_TO_DEG, 0.0 };
    }
    return { std::atan2( colY[2], colZ[2] ) * RAD_TO_DEG,
             std::atan2( -colX[2], cy ) * RAD_TO_DEG,
             std::atan2( colX[1], colX[0] ) * RAD_TO_DEG };
}

double BoxSignedClearance( const AABB_3D& aA, const AABB_3D& aB,
                           std::array<double, 3>& aOutOvMin,
                           std::array<double, 3>& aOutOvMax )
{
    double maxGap = -1e30;
    double minPen = 1e30;
    bool   overlapsAll = true;

    for( int k = 0; k < 3; ++k )
    {
        aOutOvMin[k] = std::max( aA.mn[k], aB.mn[k] );
        aOutOvMax[k] = std::min( aA.mx[k], aB.mx[k] );
        double gap = aOutOvMin[k] - aOutOvMax[k];
        if( gap > 0.0 )
        {
            overlapsAll = false;
            maxGap = std::max( maxGap, gap );
        }
        else
        {
            minPen = std::min( minPen, -gap );
        }
    }

    if( overlapsAll )
        return -minPen; // Negative = penetration depth
    return maxGap;
}

} // namespace

std::array<double, 3> RotatePointXYZ( const std::array<double, 3>& aPt,
                                      const std::array<double, 3>& aRotDeg )
{
    const double cx = std::cos( aRotDeg[0] * DEG_TO_RAD );
    const double sx = std::sin( aRotDeg[0] * DEG_TO_RAD );
    const double cy = std::cos( aRotDeg[1] * DEG_TO_RAD );
    const double sy = std::sin( aRotDeg[1] * DEG_TO_RAD );
    const double cz = std::cos( aRotDeg[2] * DEG_TO_RAD );
    const double sz = std::sin( aRotDeg[2] * DEG_TO_RAD );

    // Matches pcbnew/assembly/assembly_model.cpp & OCCT InstanceTransform: Rz * Ry * Rx * p
    const std::array<double, 3> x{ aPt[0], cx * aPt[1] - sx * aPt[2], sx * aPt[1] + cx * aPt[2] };
    const std::array<double, 3> y{ cy * x[0] + sy * x[2], x[1], -sy * x[0] + cy * x[2] };
    return { cz * y[0] - sz * y[1], sz * y[0] + cz * y[1], y[2] };
}

std::array<double, 3> TransformPoint( const std::array<double, 3>& aPt,
                                      const MB_TRANSFORM_3D&       aXform )
{
    auto r = RotatePointXYZ( aPt, aXform.rotation_deg );
    return { r[0] + aXform.translation_mm[0], r[1] + aXform.translation_mm[1],
             r[2] + aXform.translation_mm[2] };
}

bool ResolveConnectorMates( MB_ASSEMBLY& aAssembly, std::vector<std::string>& aErrors )
{
    aErrors.clear();

    // Load connector metadata for every board instance
    std::map<std::string, MB_MODULE> modByInst;
    for( const auto& inst : aAssembly.instances )
    {
        const auto pcbPath = aAssembly.ResolvePath( inst.pcb_path );
        if( !pcbPath.empty() && std::filesystem::exists( pcbPath ) )
            modByInst[inst.id] = DiscoverChildModule( pcbPath, aAssembly.base_dir, inst.id );
    }

    // Topological / iterative resolution (supports chains like motherboard -> mezzanine -> sensor)
    std::set<std::string> resolved;
    for( const auto& inst : aAssembly.instances )
    {
        if( inst.fixed )
            resolved.insert( inst.id );
    }
    if( resolved.empty() && !aAssembly.instances.empty() )
        resolved.insert( aAssembly.instances.front().id );

    std::vector<bool> mateDone( aAssembly.mates.size(), false );
    bool              progress = true;

    while( progress )
    {
        progress = false;
        for( size_t i = 0; i < aAssembly.mates.size(); ++i )
        {
            if( mateDone[i] )
                continue;

            const auto& mate = aAssembly.mates[i];
            auto*       fromInst = aAssembly.FindInstance( mate.from_instance );
            auto*       toInst = aAssembly.FindInstance( mate.to_instance );
            if( !fromInst || !toInst )
            {
                aErrors.push_back( "Mate '" + mate.id + "' references unknown board instance." );
                mateDone[i] = true;
                continue;
            }

            if( !resolved.count( mate.from_instance ) )
                continue;

            const auto itFrom = modByInst.find( mate.from_instance );
            const auto itTo = modByInst.find( mate.to_instance );
            const MB_BOARD_ENTRY* fromConn =
                    ( itFrom != modByInst.end() ) ? itFrom->second.FindEntry( mate.from_connector )
                                                  : nullptr;
            const MB_BOARD_ENTRY* toConn =
                    ( itTo != modByInst.end() ) ? itTo->second.FindEntry( mate.to_connector )
                                                : nullptr;

            if( !fromConn || !toConn )
            {
                aErrors.push_back( "Mate '" + mate.id + "' could not find connectors "
                                   + mate.from_instance + ":" + mate.from_connector + " / "
                                   + mate.to_instance + ":" + mate.to_connector + "." );
                mateDone[i] = true;
                continue;
            }

            const double fromThick = itFrom->second.board_thickness_mm;
            const double toThick = itTo->second.board_thickness_mm;

            // In KiCad STEP export, board top surface is Z = 0 and bottom surface is Z = -thickness
            // (or Z in [0, thickness]; we use board-local Z=thickness/2 top, -thickness/2 bottom
            // consistently with our 3D renderer and STEP standoff).
            const double fromZ = ( fromConn->side == "bottom" ) ? -fromThick : 0.0;
            const double normalSign = ( fromConn->side == "bottom" ) ? -1.0 : 1.0;

            // Connector local anchor on parent board (KiCad PCB Y is down; STEP negates Y,
            // so we keep board-local X, -Y for 3D right-handed space consistently).
            const std::array<double, 3> fromLocalPt{ fromConn->x_mm + mate.offset_x_mm,
                                                     -fromConn->y_mm + mate.offset_y_mm,
                                                     fromZ + normalSign * mate.standoff_mm };
            const std::array<double, 3> targetWorldPt =
                    TransformPoint( fromLocalPt, fromInst->transform );

            // Relative rotation: align toConn orientation to fromConn + user rotate_deg,
            // plus optional 180 deg Y flip for face-to-face mating (mirrors X for PinHeader/PinSocket).
            const double relYaw = fromConn->rot_deg - toConn->rot_deg + mate.rotate_deg;
            const std::array<double, 3> relRot{ 0.0, mate.flip ? 180.0 : 0.0, relYaw };
            toInst->transform.rotation_deg =
                    ComposeEulerXYZ( fromInst->transform.rotation_deg, relRot );

            // Connector local anchor on child board
            const double toZ = ( toConn->side == "bottom" ) ? -toThick : 0.0;
            const std::array<double, 3> toLocalPt{ toConn->x_mm, -toConn->y_mm, toZ };
            const std::array<double, 3> toRotated =
                    RotatePointXYZ( toLocalPt, toInst->transform.rotation_deg );

            toInst->transform.translation_mm = { targetWorldPt[0] - toRotated[0],
                                                 targetWorldPt[1] - toRotated[1],
                                                 targetWorldPt[2] - toRotated[2] };

            resolved.insert( mate.to_instance );
            mateDone[i] = true;
            progress = true;
        }
    }

    for( size_t i = 0; i < aAssembly.mates.size(); ++i )
    {
        if( !mateDone[i] )
            aErrors.push_back( "Mate '" + aAssembly.mates[i].id
                               + "' could not be resolved (cyclic or disconnected anchor)." );
    }

    return aErrors.empty();
}

std::vector<MB_COLLISION_INFO> CheckAssemblyInterferences( const MB_ASSEMBLY& aAssembly,
                                                           double             aMinClearanceMm )
{
    struct WORLD_BOX
    {
        std::string instance_id;
        std::string component_ref;
        bool        is_connector = false;
        AABB_3D     box;
    };

    // Build set of intentionally mated connector pairs so mated headers don't false-positive
    // when their bodies touch/engage, while board-to-board or non-mated component overlaps DO trigger!
    std::set<std::pair<std::string, std::string>> matedPairs;
    for( const auto& m : aAssembly.mates )
    {
        const std::string a = m.from_instance + ":" + m.from_connector;
        const std::string b = m.to_instance + ":" + m.to_connector;
        matedPairs.insert( { a, b } );
        matedPairs.insert( { b, a } );
    }

    std::vector<WORLD_BOX> boxes;

    for( const auto& inst : aAssembly.instances )
    {
        const auto pcbPath = aAssembly.ResolvePath( inst.pcb_path );
        if( pcbPath.empty() || !std::filesystem::exists( pcbPath ) )
            continue;

        const MB_PCB_GEOMETRY geom = ExtractPcbGeometry( pcbPath );
        if( !geom.valid )
            continue;

        // Board substrate box (note: PCB Y is negated into right-handed 3D Y)
        const std::array<double, 3> bMin{ geom.min_x_mm, -geom.max_y_mm, -geom.thickness_mm };
        const std::array<double, 3> bMax{ geom.max_x_mm, -geom.min_y_mm, 0.0 };
        boxes.push_back( { inst.id, "BOARD", false, TransformBox( bMin, bMax, inst.transform ) } );

        // Component boxes
        for( const auto& comp : geom.components )
        {
            const double hw = comp.width_mm * 0.5;
            const double hd = comp.depth_mm * 0.5;
            const double z0 = ( comp.side == "bottom" ) ? ( -geom.thickness_mm - comp.height_mm )
                                                        : 0.0;
            const double z1 = ( comp.side == "bottom" ) ? -geom.thickness_mm : comp.height_mm;
            const std::array<double, 3> cMin{ comp.x_mm - hw, -comp.y_mm - hd, z0 };
            const std::array<double, 3> cMax{ comp.x_mm + hw, -comp.y_mm + hd, z1 };
            boxes.push_back(
                    { inst.id, comp.reference, comp.is_connector,
                      TransformBox( cMin, cMax, inst.transform ) } );
        }
    }

    std::vector<MB_COLLISION_INFO> collisions;
    for( size_t i = 0; i < boxes.size(); ++i )
    {
        for( size_t j = i + 1; j < boxes.size(); ++j )
        {
            if( boxes[i].instance_id == boxes[j].instance_id )
                continue;

            // Skip intentional mated connector-to-connector engagement
            if( boxes[i].is_connector && boxes[j].is_connector )
            {
                const std::string ka = boxes[i].instance_id + ":" + boxes[i].component_ref;
                const std::string kb = boxes[j].instance_id + ":" + boxes[j].component_ref;
                if( matedPairs.count( { ka, kb } ) )
                    continue;
            }

            std::array<double, 3> ovMin, ovMax;
            const double          clearance =
                    BoxSignedClearance( boxes[i].box, boxes[j].box, ovMin, ovMax );
            if( clearance < aMinClearanceMm - 1e-4 )
            {
                MB_COLLISION_INFO info;
                info.first_instance = boxes[i].instance_id;
                info.first_component = boxes[i].component_ref;
                info.second_instance = boxes[j].instance_id;
                info.second_component = boxes[j].component_ref;
                info.clearance_mm = clearance;
                info.overlap_min = ovMin;
                info.overlap_max = ovMax;
                collisions.push_back( std::move( info ) );
            }
        }
    }

    return collisions;
}

std::string ToAssemblyManifestJson( const MB_ASSEMBLY& aAssembly )
{
    nlohmann::json j;
    j["schema"] = 1;
    j["name"] = aAssembly.name.empty() ? "multiboard_assembly" : aAssembly.name;
    j["anchor"] = "";
    j["instances"] = nlohmann::json::array();
    j["mates"] = nlohmann::json::array();

    for( const auto& inst : aAssembly.instances )
    {
        if( inst.fixed && j["anchor"].get<std::string>().empty() )
            j["anchor"] = inst.id;

        const auto absPcb = aAssembly.ResolvePath( inst.pcb_path );
        j["instances"].push_back(
                { { "id", inst.id },
                  { "source", absPcb.string() },
                  { "kind", "board" },
                  { "transform",
                    { { "translation",
                        { inst.transform.translation_mm[0], inst.transform.translation_mm[1],
                          inst.transform.translation_mm[2] } },
                      { "rotation",
                        { inst.transform.rotation_deg[0], inst.transform.rotation_deg[1],
                          inst.transform.rotation_deg[2] } } } } } );
    }

    if( j["anchor"].get<std::string>().empty() && !aAssembly.instances.empty() )
        j["anchor"] = aAssembly.instances.front().id;

    return j.dump( 2 );
}

} // namespace MULTIBOARD
