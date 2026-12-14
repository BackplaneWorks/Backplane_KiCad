/*
 * KiRouter - a push-and-(sometimes-)shove PCB router
 *
 * Copyright (C) 2013-2014 CERN
 * Copyright The KiCad Developers, see AUTHORS.txt for contributors.
 * Author: Tomasz Wlostowski <tomasz.wlostowski@cern.ch>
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

#ifndef __PNS_DRAGGER_H
#define __PNS_DRAGGER_H

#include <memory>
#include <math/vector2d.h>

#include "pns_node.h"
#include "pns_via.h"
#include "pns_line.h"
#include "pns_drag_algo.h"
#include "pns_itemset.h"
#include "pns_layerset.h"
#include "pns_mouse_trail_tracer.h"

namespace PNS {

class ROUTER;
class SHOVE;
class OPTIMIZER;

/**
 * DRAGGER
 *
 * Via, segment and corner dragging algorithm.
 */
class DRAGGER : public DRAG_ALGO
{
public:
     DRAGGER( ROUTER* aRouter );
    ~DRAGGER();

    /**
     * Function Start()
     *
     * Starts routing a single track at point aP, taking item aStartItem as anchor
     * (unless NULL). Returns true if a dragging operation has started.
     */
    virtual bool Start( const VECTOR2I& aP, ITEM_SET& aPrimitives ) override;

    /**
     * Function Drag()
     *
     * Drags the current segment/corner/via to the point aP.
     * @return true, if dragging finished with success.
     */
    bool Drag( const VECTOR2I& aP ) override;

    /**
     * Function FixRoute()
     *
     * Checks if the result of current dragging operation is correct
     * and eventually commits it to the world.
     * @return true, if dragging finished with success.
     */
    bool FixRoute( bool aForceCommit ) override;

    /**
     * Function CurrentNode()
     *
     * Returns the most recent world state, including all
     * items changed due to dragging operation.
     */
    NODE* CurrentNode() const override;

    /**
     * Function CurrentNets()
     *
     * Returns the net(s) of currently routed track(s).
     */
    const std::vector<NET_HANDLE> CurrentNets() const override;

    /**
     * Function CurrentLayer()
     *
     * Returns the layer of currently routed track.
     */
    int CurrentLayer() const override
    {
        return m_draggedLine.Layer();
    }

    const LINE& GetOriginalLine()
    {
        return m_draggedLine;
    }

    const LINE& GetLastDragSolution()
    {
        return m_lastDragSolution;
    }

    /**
     * Return true if \a aItem is a world item that moves with the drag: a link of the original
     * line, or the dragged via and the tracks attached to it.  Snapping to such an item pins the
     * cursor to its pre-drag position.
     */
    bool IsDragOrigin( const ITEM* aItem ) const;

    /**
     * Function Traces()
     *
     * Returns the set of dragged items.
     */
    const ITEM_SET Traces() override;

    void SetMode( PNS::DRAG_MODE aDragMode ) override;

    PNS::DRAG_MODE Mode() const override;

    bool GetForceMarkObstaclesMode( bool* aDragStatus ) const override
    {
        *aDragStatus = m_dragStatus;
        return m_forceMarkObstaclesMode;
    }

private:
    const ITEM_SET findViaFanoutByHandle ( NODE *aNode, const VIA_HANDLE& handle );

    bool dragMarkObstacles( const VECTOR2I& aP );
    bool dragShove(const VECTOR2I& aP );
    bool dragWalkaround(const VECTOR2I& aP );

    /**
     * Drag to the reachable point closest to \a aP on the way from the last reachable point.
     *
     * Used when walkaround cannot solve the drag at \a aP itself.
     *
     * @return true if m_lastNode holds a valid solution.
     */
    bool dragWalkaroundNearest( const VECTOR2I& aP );

    bool startDragSegment( const VECTOR2D& aP, SEGMENT* aSeg );
    bool startDragArc( const VECTOR2D& aP, ARC* aArc );
    bool startDragVia( VIA* aVia );
    bool startDragVias( const VECTOR2I& aP, const ITEM_SET& aVias );

    /**
     * Drag the vias in \a aHandles, found in \a aNode, together with their fanout.
     *
     * The first via goes to \a aP and the others keep their initial offsets to it.
     */
    bool dragViasMarkObstacles( const std::vector<VIA_HANDLE>& aHandles, NODE* aNode,
                                const VECTOR2I& aP );
    bool dragViasWalkaround( const std::vector<VIA_HANDLE>& aHandles, NODE* aNode,
                             const VECTOR2I& aP );

    ///< Where the via at \a aIndex has to go when the first dragged via is at \a aP.
    VECTOR2I viaTarget( size_t aIndex, const VECTOR2I& aP ) const;

    /**
     * Find the other dragged via a fanout line of the via at \a aIndex ends on.
     *
     * @return the index of that via in \a aHandles or -1 if the line ends elsewhere.
     */
    int findViaAtLineEnd( const std::vector<VIA_HANDLE>& aHandles, size_t aIndex,
                          const LINE& aLine ) const;
    void optimizeAndUpdateDraggedLine( LINE& aDragged, const LINE& aOrig, const VECTOR2I& aP );
    bool propagateViaForces( NODE* node, std::set<VIA*>& vias );
    bool tryWalkaround( NODE* aNode, LINE& aOrig, LINE& aWalk );
    VVIA* checkVirtualVia( const VECTOR2D& aP, SEGMENT* aSeg );

    /// When the cursor is unreachable (e.g. inside a colliding hull), find the best
    /// anchor vertex to preserve through optimizer.
    VECTOR2I bestAnchorForPoint( const SHAPE_LINE_CHAIN& aLine, const VECTOR2I& aP ) const;

    /// Returns true if the vertex at aVertexIndex has a non-obtuse corner
    bool pointHasBadCorner( const SHAPE_LINE_CHAIN& aLine, int aVertexIndex ) const;


    ///< The dragged vias, the one picked up by the cursor first.  m_draggedVias follows them
    ///< as the shove algorithm moves them around.
    std::vector<VIA_HANDLE> m_initialVias;
    std::vector<VIA_HANDLE> m_draggedVias;

    NODE*                  m_lastNode;
    NODE*                  m_preDragNode;
    int                    m_mode;
    LINE                   m_draggedLine;
    LINE                   m_lastDragSolution;
    std::unique_ptr<SHOVE> m_shove;
    int                    m_draggedSegmentIndex;
    bool                   m_dragStatus;
    PNS_MODE               m_currentMode;
    ITEM_SET               m_origViaConnections;
    VECTOR2D               m_lastValidPoint;

    /// Contains the list of items that are currently modified by the dragger
    ITEM_SET               m_draggedItems;

    /// If true, moves the connection lines without maintaining 45 degrees corners
    bool                   m_freeAngleMode;
    bool                   m_forceMarkObstaclesMode;
    MOUSE_TRAIL_TRACER     m_mouseTrailTracer;
};

}

#endif
