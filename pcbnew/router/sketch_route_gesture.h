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
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */


#ifndef SKETCH_ROUTE_GESTURE_H
#define SKETCH_ROUTE_GESTURE_H

#include <vector>

#include <geometry/shape_line_chain.h>
#include <math/vector2d.h>

/**
 * The geometry of the Sketch Route gestures: what a stroke swept across the board picks, and
 * what a freehand stroke becomes as a guide.  Nothing here knows about the board or the view,
 * so the tool and the tests ask the same questions.
 */
namespace SKETCH_GESTURE
{

/**
 * An unrouted connection as the pointer sees it: its two ends, and how far from each end's
 * anchor the item there (a pad, usually) still counts as touched.
 */
struct RATLINE
{
    VECTOR2I m_a;
    VECTOR2I m_b;
    int      m_radiusA = 0;
    int      m_radiusB = 0;
};

/**
 * Whether a stroke picks a connection: it crosses the ratsnest line, or passes within
 * \a aBrush of the item at either end.  A stroke of one point is a click.
 */
bool Hits( const std::vector<VECTOR2I>& aStroke, const RATLINE& aLine, int aBrush );

/// The connections a stroke picks, as indices into \a aLines, in the order the stroke meets them
std::vector<int> Sweep( const std::vector<VECTOR2I>& aStroke, const std::vector<RATLINE>& aLines,
                        int aBrush );

/**
 * A freehand stroke as a guide: the points that matter (Douglas-Peucker, no point of the
 * stroke further than \a aTolerance from the result), ends kept, repeats dropped.
 */
SHAPE_LINE_CHAIN Simplify( const std::vector<VECTOR2I>& aPoints, int aTolerance );

/**
 * Half the width of the ribbon a bundle of \a aCount tracks takes along its guide, the same
 * room the router gives it (SKETCH_ROUTER's corridor when m_guideHalfWidth is 0).
 *
 * @param aPitch track width plus clearance of the widest member
 */
int RibbonHalfWidth( int aCount, int aPitch, int aViaDiameter, int aClearance );

} // namespace SKETCH_GESTURE

#endif // SKETCH_ROUTE_GESTURE_H
