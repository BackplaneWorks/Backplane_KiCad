/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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
 * along with this program; if not, you may find one here:
 * http://www.gnu.org/licenses/old-licenses/gpl-2.0.html
 * or you may search the http://www.gnu.org website for the version 2 license,
 * or you may write to the Free Software Foundation, Inc.,
 * 51 Franklin Street, Fifth Floor, Boston, MA  02110-1301, USA
 */

#ifndef POLY_RECT_CLIPPER_H
#define POLY_RECT_CLIPPER_H

#include <memory>

#include <math/box2.h>

class SHAPE_POLY_SET;

/**
 * Cuts the parts that lie in given rectangles out of a polygon set.
 *
 * A boolean operation takes longer per vertex the larger the polygon is, because every edge a
 * scanline crosses is revisited at each vertex.  Cutting a large polygon into the cells of a
 * grid that way costs a pass over all of it for every row of cells.  This goes over the
 * outlines once for each rectangle and only merges what is left of them, so that a plane with
 * thousands of holes can be taken apart, worked on cell by cell and put together again for
 * much less than working on it as a whole.
 *
 * The polygon set may be fractured, but must be free of arcs.  Clip() may be called from
 * several threads at once.
 */
class POLY_RECT_CLIPPER
{
public:
    POLY_RECT_CLIPPER( const SHAPE_POLY_SET& aPolys );
    ~POLY_RECT_CLIPPER();

    /**
     * @return the part of the polygon set inside \a aRect, as outlines with holes.
     */
    SHAPE_POLY_SET Clip( const BOX2I& aRect ) const;

private:
    struct IMPL;
    std::unique_ptr<IMPL> m_impl;
};

#endif // POLY_RECT_CLIPPER_H
