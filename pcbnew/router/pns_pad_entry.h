/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#ifndef PNS_PAD_ENTRY_H
#define PNS_PAD_ENTRY_H

#include <array>
#include <vector>

#include <geometry/direction45.h>
#include <geometry/shape_line_chain.h>
#include <math/vector2d.h>

namespace PNS {

class ITEM;
class LINE;
class NODE;

/**
 * Orthogonal pad entry and exit ("Orthogonal pad entry/exit" in the router settings).
 *
 * A track that starts or ends in a pad leaves it along one of the pad's own four axes (its
 * local +x, +y, -x and -y, so the footprint's and the pad's rotation are followed) on a straight
 * stub that reaches a track width past the pad edge, and only bends after that, by 45 degrees
 * (or 90 in the 90-degree corner modes).
 */
namespace PAD_ENTRY {

enum class RESULT
{
    NOT_A_PAD,      ///< the line does not start inside a pad this applies to: left alone
    ALREADY_CLEAN,  ///< the line already leaves the pad cleanly: left alone
    FIXED,          ///< the start of the line was rebuilt
    NOT_POSSIBLE    ///< no clean exit fits (it would collide or fold back): left alone
};

/// The items whose exits are made orthogonal: pads (SOLIDs) with a shape on aLayer.
bool AppliesTo( const ITEM* aItem, int aLayer );

/// The pad's four local axes (+x, +y, -x, -y) in board coordinates, as unit vectors.
std::array<VECTOR2D, 4> PadAxes( const ITEM* aPad );

/// Distance from aFrom (inside the pad) along the unit vector aDir to the edge of the pad's copper
/// on aLayer; 0 when aFrom is not inside it.
int DistanceToPadEdge( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom, const VECTOR2D& aDir );

/// The end of the straight stub that leaves the pad from aFrom along aDir and reaches aWidth past
/// the pad edge.
VECTOR2I StubEnd( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom, const VECTOR2D& aDir,
                  int aWidth );

/// The four orthogonal breakouts of a pad from aFrom, as 2-point chains (pad point, stub end).
std::vector<SHAPE_LINE_CHAIN> Breakouts( const ITEM* aPad, int aLayer, const VECTOR2I& aFrom,
                                         int aWidth );

/// True when aLine (which starts inside aPad) leaves it along one of the pad's axes, at least half
/// a track width past the pad edge before its first bend, and that bend is not acute.
bool IsCleanExit( const SHAPE_LINE_CHAIN& aLine, const ITEM* aPad, int aLayer, int aWidth );

/**
 * Rebuild the start of aLine so that it leaves aPad cleanly.  The first few vertices of the line
 * are replaced by a stub along one of the pad's axes and a 45 (or 90) degree connection back
 * onto the rest of the line, which is kept as it is.
 *
 * @param aLine      the line; its first point is inside aPad. Changed only when FIXED is returned.
 * @param aProto     gives the width, layer and net that collisions are checked with.
 * @param aNode      when not null, only exits that do not collide in it are accepted (in this
 *                   case or when aAllowColliding, the least colliding one is taken if none is free).
 * @param aMaxJoin   the furthest vertex of the original line the new exit may join onto.
 */
RESULT FixExit( SHAPE_LINE_CHAIN& aLine, const ITEM* aPad, const LINE& aProto, NODE* aNode,
                bool aAllowColliding, DIRECTION_45::CORNER_MODE aCornerMode, int aMaxJoin = 3 );

/**
 * Make the exit from aStartPad (when not null) and the entry into aEndPad (when not null) of
 * aLine clean, keeping what it can of the rest.
 *
 * @return true when aLine was changed.
 */
bool Enforce( LINE& aLine, const ITEM* aStartPad, const ITEM* aEndPad, NODE* aNode,
              bool aAllowColliding, DIRECTION_45::CORNER_MODE aCornerMode );

} // namespace PAD_ENTRY

} // namespace PNS

#endif // PNS_PAD_ENTRY_H
