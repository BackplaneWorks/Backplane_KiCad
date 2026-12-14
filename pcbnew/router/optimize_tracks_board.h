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

#ifndef OPTIMIZE_TRACKS_BOARD_H
#define OPTIMIZE_TRACKS_BOARD_H

#include <vector>

class BOARD;
class BOARD_CONNECTED_ITEM;
class BOARD_ITEM;
class COMMIT;


struct OPTIMIZE_TRACKS_RESULT
{
    /// Lines (chains of tracks between joints) found among the requested tracks
    int m_considered = 0;

    /// Lines rewritten shorter or with fewer corners
    int m_optimized = 0;

    /// Lines left alone because they are differential pair members, contain arcs or are locked
    int m_skipped = 0;

    /// Of the skipped lines, those on a differential pair net
    int m_skippedDiffPair = 0;

    /// Of the skipped lines, those with arcs
    int m_skippedArcs = 0;

    /// Of the skipped lines, those with a locked track
    int m_skippedLocked = 0;

    /// Tracks created in place of the old ones (only ones still on the board at the end)
    std::vector<BOARD_ITEM*> m_added;

    /// Tracks taken off the board (the requested ones and the rest of their lines)
    std::vector<BOARD_ITEM*> m_removed;
};


/**
 * Optimize the lines \a aTracks belong to as the router's Optimize Selected Tracks does
 * (merge segments, obtuse and colinear corners, pad entries, fanouts), on a router of its own
 * rather than an editor's, so it runs headless.
 *
 * Differential pair members, lines with arcs and lines with a locked track are skipped; a line
 * whose optimized form would collide is left as it is.  Items in \a aTracks that are not tracks or arcs are ignored.
 *
 * Removals and the new tracks go to \a aCommit, which the caller pushes or reverts.  Zones are
 * not refilled.
 *
 * @param aRestrictAngles keep the optimized lines to obtuse corners (the router's setting)
 */
OPTIMIZE_TRACKS_RESULT OptimizeTracksOnBoard( BOARD* aBoard,
                                              const std::vector<BOARD_CONNECTED_ITEM*>& aTracks,
                                              COMMIT* aCommit, bool aRestrictAngles = false );

#endif // OPTIMIZE_TRACKS_BOARD_H
