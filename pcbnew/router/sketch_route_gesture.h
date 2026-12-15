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
 * Half the width of the band the tracks of a bundle take side by side: their widths, the
 * clearance between each two neighbours, and half a clearance outside the first and the last.
 * It shows the copper to come, not the room the router searches for a way in, which is wider.
 *
 * @param aWidths track width of each connection, in the order they are picked
 * @param aClearances clearance of each, as many as there are widths
 */
int RibbonHalfWidth( const std::vector<int>& aWidths, const std::vector<int>& aClearances );

} // namespace SKETCH_GESTURE

#endif // SKETCH_ROUTE_GESTURE_H
