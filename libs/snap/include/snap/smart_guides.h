/*
 * This program source code file is part of KiCad, a free EDA CAD application.
 *
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 3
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

#ifndef SNAP_SMART_GUIDES_H
#define SNAP_SMART_GUIDES_H

#include <snap/snap_resolver.h>

#include <chrono>
#include <cstddef>
#include <optional>
#include <vector>


/// A point on a stationary object that the user picked up as an alignment reference.
struct SNAP_SMART_GUIDE_REFERENCE
{
    SNAP_STABLE_ID id;
    VECTOR2I       position;
};


/// Whether the acquired references also offer guides that are neither horizontal nor vertical.
enum class SNAP_SMART_GUIDE_DIAGONALS
{
    /// Horizontal and vertical guides only.
    OFF,

    /// Also 45 degree guides through each reference, and guides along and across the line
    /// joining each pair.  A horizontal or vertical guide in reach is always taken first.
    ON,

    /// The same guides, taken ahead of the horizontal and vertical ones: the user asked for them.
    PREFERRED
};


/**
 * Alignment references acquired by brushing the cursor over them during a drag.
 *
 * Bounding-box alignment offers every nearby object at once, which on a dense board is mostly
 * noise.  Here the user names the objects that matter by passing the cursor over them; only
 * those few then offer guides: a horizontal and a vertical line through each, and through the
 * midpoint of each pair.  On request they also offer the two 45 degree lines through each, and
 * for each pair the line joining the two and the lines across it at either end, so an object
 * can be lined up with a row that runs at any angle.
 *
 * The class holds positions and identities only, never item pointers, so a reference whose item
 * is deleted mid-drag is merely stale rather than dangling.
 */
class SNAP_SMART_GUIDES
{
public:
    using CLOCK = std::chrono::steady_clock;

    static constexpr size_t DEFAULT_CAPACITY = 3;

    /// How long the cursor has to rest on a point before it is acquired.  Long enough that
    /// sweeping across a row of pads acquires none of them, short enough not to feel like a wait.
    static constexpr CLOCK::duration DEFAULT_DWELL = std::chrono::milliseconds( 120 );

    /**
     * Set how many references are kept.  The least recently acquired are dropped first.
     */
    void SetCapacity( size_t aCapacity );
    size_t Capacity() const { return m_capacity; }

    void SetDwell( CLOCK::duration aDwell ) { m_dwell = aDwell; }

    /**
     * Acquire a reference now, making it the most recent one.
     *
     * Acquiring a reference that is already held refreshes its position and recency.
     *
     * @return true if the held references or their order changed.
     */
    bool Acquire( const SNAP_SMART_GUIDE_REFERENCE& aReference );

    /**
     * Report where the cursor is, and which acquirable points are around it.
     *
     * The nearest point within \a aCaptureRadius is acquired once the cursor has stayed on it
     * for the dwell time.  A point that is already held is refreshed at once.
     *
     * @param aCursor the raw cursor position, before any snapping.
     * @param aNearby the acquirable points near the cursor.
     * @param aCaptureRadius how close the cursor must be to a point to pick it up.
     * @param aNow the time of this report.
     * @return true if the held references or their order changed.
     */
    bool Brush( const VECTOR2I& aCursor, const std::vector<SNAP_SMART_GUIDE_REFERENCE>& aNearby,
                int aCaptureRadius, CLOCK::time_point aNow );

    void Clear();

    /// The held references, most recently acquired first.
    const std::vector<SNAP_SMART_GUIDE_REFERENCE>& References() const { return m_references; }

    /**
     * The point halfway between two references.
     *
     * Odd sums truncate toward zero, the same rule the Center Between Two Items command uses, so
     * dragging onto a midpoint guide and running the command land on the same coordinate.
     */
    static VECTOR2I Midpoint( const VECTOR2I& aFirst, const VECTOR2I& aSecond );

    /**
     * Offer the guides that pass within \a aRadius of the moving object.
     *
     * Each guide fixes one coordinate, so a horizontal and a vertical guide can hold together
     * and one guide leaves the other axis to the grid.
     *
     * @param aContext the drag being resolved; guides solve for its source point.
     * @param aMovingPoints the points of the moving object that may sit on a guide, at the
     *                      position the object has when the source point is at the cursor.  If
     *                      empty, the source point itself is used.
     * @param aRadius how far a moving point may be from a guide and still snap to it.
     * @param aOvershoot how far the drawn guide runs past the reference and the moving point.
     * @param aMidpoints whether pairs of references also offer their midpoint.
     * @param aDiagonals whether the references also offer 45 degree and two-point guides.  Such
     *                   a guide is a line the source point is put on; with one on either axis,
     *                   or a second oblique one, it pins the point where the two cross, as long
     *                   as that is still near the cursor.
     */
    std::vector<SNAP_CANDIDATE> Collect( const SNAP_SOURCE_CONTEXT& aContext,
                                         const std::vector<VECTOR2I>& aMovingPoints, int aRadius,
                                         int aOvershoot = 0, bool aMidpoints = true,
                                         SNAP_SMART_GUIDE_DIAGONALS aDiagonals = SNAP_SMART_GUIDE_DIAGONALS::OFF ) const;

    /// True for the snap ids Collect() hands out.
    static bool IsSmartGuide( const SNAP_STABLE_ID& aId );

private:
    struct PENDING
    {
        SNAP_STABLE_ID    id;
        CLOCK::time_point since;
    };

    size_t                                  m_capacity = DEFAULT_CAPACITY;
    CLOCK::duration                         m_dwell = DEFAULT_DWELL;
    std::vector<SNAP_SMART_GUIDE_REFERENCE> m_references;
    std::optional<PENDING>                  m_pending;
};

#endif
