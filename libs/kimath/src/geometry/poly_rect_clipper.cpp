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

#include <geometry/poly_rect_clipper.h>

#include <algorithm>
#include <vector>

#include <clipper2/clipper.h>

#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>


/// How many consecutive points of a path share a bounding box
static const size_t RUN_LENGTH = 32;


struct POLY_RECT_CLIPPER::IMPL
{
    Clipper2Lib::Paths64             paths;
    std::vector<Clipper2Lib::Rect64> bounds;

    /// The bounding boxes of the runs of points of each path that is long enough to have them
    std::vector<std::vector<Clipper2Lib::Rect64>> runs;
};


POLY_RECT_CLIPPER::POLY_RECT_CLIPPER( const SHAPE_POLY_SET& aPolys ) :
        m_impl( std::make_unique<IMPL>() )
{
    for( int ii = 0; ii < aPolys.OutlineCount(); ++ii )
    {
        for( int jj = 0; jj <= aPolys.HoleCount( ii ); ++jj )
        {
            const SHAPE_LINE_CHAIN& chain = jj == 0 ? aPolys.COutline( ii )
                                                    : aPolys.CHole( ii, jj - 1 );

            if( chain.PointCount() < 3 )
                continue;

            Clipper2Lib::Path64 path;
            path.reserve( chain.PointCount() );

            for( const VECTOR2I& pt : chain.CPoints() )
                path.emplace_back( pt.x, pt.y );

            // The pieces are merged by winding number, so the holes have to run against the
            // outlines whichever way they were drawn
            if( Clipper2Lib::IsPositive( path ) != ( jj == 0 ) )
                std::reverse( path.begin(), path.end() );

            std::vector<Clipper2Lib::Rect64> runs;

            if( path.size() > 4 * RUN_LENGTH )
            {
                runs.reserve( path.size() / RUN_LENGTH + 1 );

                for( size_t start = 0; start < path.size(); start += RUN_LENGTH )
                {
                    size_t              end = std::min( start + RUN_LENGTH, path.size() );
                    Clipper2Lib::Rect64 box( path[start].x, path[start].y, path[start].x, path[start].y );

                    for( size_t kk = start + 1; kk < end; ++kk )
                    {
                        box.left = std::min( box.left, path[kk].x );
                        box.right = std::max( box.right, path[kk].x );
                        box.top = std::min( box.top, path[kk].y );
                        box.bottom = std::max( box.bottom, path[kk].y );
                    }

                    runs.push_back( box );
                }
            }

            m_impl->bounds.push_back( Clipper2Lib::GetBounds( path ) );
            m_impl->paths.push_back( std::move( path ) );
            m_impl->runs.push_back( std::move( runs ) );
        }
    }
}


POLY_RECT_CLIPPER::~POLY_RECT_CLIPPER() = default;


static SHAPE_LINE_CHAIN toChain( const Clipper2Lib::Path64& aPath )
{
    std::vector<VECTOR2I> points;

    points.reserve( aPath.size() );

    for( const Clipper2Lib::Point64& pt : aPath )
        points.emplace_back( (int) pt.x, (int) pt.y );

    return SHAPE_LINE_CHAIN( points, true );
}


static void addPolygons( const Clipper2Lib::PolyPath64& aParent, SHAPE_POLY_SET& aPolys )
{
    for( const std::unique_ptr<Clipper2Lib::PolyPath64>& outline : aParent )
    {
        int idx = aPolys.AddOutline( toChain( outline->Polygon() ) );

        for( const std::unique_ptr<Clipper2Lib::PolyPath64>& hole : *outline )
        {
            aPolys.AddHole( toChain( hole->Polygon() ), idx );

            // Whatever lies in a hole is a polygon of its own
            addPolygons( *hole, aPolys );
        }
    }
}


SHAPE_POLY_SET POLY_RECT_CLIPPER::Clip( const BOX2I& aRect ) const
{
    Clipper2Lib::Rect64     rect( aRect.GetX(), aRect.GetY(), aRect.GetRight(), aRect.GetBottom() );
    Clipper2Lib::RectClip64 rectClip( rect );
    Clipper2Lib::Paths64    pieces;
    Clipper2Lib::Paths64    subject;

    for( size_t ii = 0; ii < m_impl->paths.size(); ++ii )
    {
        const Clipper2Lib::Rect64& bounds = m_impl->bounds[ii];

        if( !rect.Intersects( bounds ) )
            continue;

        if( rect.Contains( bounds ) )
        {
            pieces.push_back( m_impl->paths[ii] );
            continue;
        }

        const Clipper2Lib::Path64&              path = m_impl->paths[ii];
        const std::vector<Clipper2Lib::Rect64>& runs = m_impl->runs[ii];

        subject.resize( 1 );
        subject[0].clear();

        if( runs.empty() )
        {
            subject[0] = path;
        }
        else
        {
            // The points between the ends of a run that stays on the far side of one of the
            // borders don't change which way the path goes around the rectangle, and most
            // runs of a path that is much larger than the rectangle do
            for( size_t run = 0; run < runs.size(); ++run )
            {
                const Clipper2Lib::Rect64& box = runs[run];
                size_t                     start = run * RUN_LENGTH;
                size_t                     end = std::min( start + RUN_LENGTH, path.size() );

                if( box.right < rect.left || box.left > rect.right || box.bottom < rect.top
                        || box.top > rect.bottom )
                {
                    subject[0].push_back( path[start] );

                    if( end - 1 > start )
                        subject[0].push_back( path[end - 1] );
                }
                else
                {
                    subject[0].insert( subject[0].end(), path.begin() + start, path.begin() + end );
                }
            }
        }

        // A path that leaves the rectangle comes back as one or more paths that follow its
        // border instead, over each other where several of them do
        for( Clipper2Lib::Path64& piece : rectClip.Execute( subject ) )
        {
            if( piece.size() < 3 )
                continue;

            // Where an edge is cut off it may end one unit short of the border, which would
            // leave a wall of that width between a hole that is cut off and the border
            for( Clipper2Lib::Point64& pt : piece )
            {
                if( std::abs( pt.x - rect.left ) <= 1 )
                    pt.x = rect.left;
                else if( std::abs( pt.x - rect.right ) <= 1 )
                    pt.x = rect.right;

                if( std::abs( pt.y - rect.top ) <= 1 )
                    pt.y = rect.top;
                else if( std::abs( pt.y - rect.bottom ) <= 1 )
                    pt.y = rect.bottom;
            }

            pieces.push_back( std::move( piece ) );
        }
    }

    SHAPE_POLY_SET result;

    if( pieces.empty() )
        return result;

    Clipper2Lib::Clipper64  merger;
    Clipper2Lib::PolyTree64 tree;

    merger.AddSubject( pieces );
    merger.Execute( Clipper2Lib::ClipType::Union, Clipper2Lib::FillRule::NonZero, tree );

    addPolygons( tree, result );
    return result;
}


namespace
{
/// An outline of the stitched set that holes may still have to be handed to
struct STITCHED_OUTLINE
{
    const Clipper2Lib::PolyPath64*   node;
    Clipper2Lib::Rect64              bounds;
    int                              polygon;
    std::vector<Clipper2Lib::Rect64> holeBounds;
};


void addStitched( const Clipper2Lib::PolyPath64& aParent, SHAPE_POLY_SET& aPolys,
                  std::vector<STITCHED_OUTLINE>& aOutlines )
{
    for( const std::unique_ptr<Clipper2Lib::PolyPath64>& outline : aParent )
    {
        int    idx = aPolys.AddOutline( toChain( outline->Polygon() ) );
        size_t entry = aOutlines.size();

        aOutlines.push_back( { outline.get(), Clipper2Lib::GetBounds( outline->Polygon() ), idx, {} } );

        for( const std::unique_ptr<Clipper2Lib::PolyPath64>& hole : *outline )
        {
            aPolys.AddHole( toChain( hole->Polygon() ), idx );
            aOutlines[entry].holeBounds.push_back( Clipper2Lib::GetBounds( hole->Polygon() ) );

            addStitched( *hole, aPolys, aOutlines );
        }
    }
}


bool isInside( const STITCHED_OUTLINE& aOutline, const Clipper2Lib::Point64& aPoint )
{
    using namespace Clipper2Lib;

    if( PointInPolygon( aPoint, aOutline.node->Polygon() ) == PointInPolygonResult::IsOutside )
        return false;

    size_t ii = 0;

    for( const std::unique_ptr<PolyPath64>& hole : *aOutline.node )
    {
        if( aOutline.holeBounds[ii++].Contains( aPoint )
                && PointInPolygon( aPoint, hole->Polygon() ) == PointInPolygonResult::IsInside )
        {
            return false;
        }
    }

    return true;
}
} // namespace


SHAPE_POLY_SET POLY_RECT_CLIPPER::Stitch( const std::vector<SHAPE_POLY_SET>& aParts,
                                          const std::vector<BOX2I>&          aRects )
{
    using namespace Clipper2Lib;

    struct OPEN_PART
    {
        const SHAPE_POLY_SET::POLYGON* polygon;
        Rect64                         bounds;
    };

    SHAPE_POLY_SET         result;
    Paths64                rings;
    std::vector<OPEN_PART> withHoles;

    std::vector<const SHAPE_POLY_SET::POLYGON*> closed;

    for( size_t ii = 0; ii < aParts.size(); ++ii )
    {
        const BOX2I& rect = aRects[ii];

        for( int jj = 0; jj < aParts[ii].OutlineCount(); ++jj )
        {
            const SHAPE_POLY_SET::POLYGON& polygon = aParts[ii].CPolygon( jj );
            const SHAPE_LINE_CHAIN&        outline = polygon.front();

            if( outline.PointCount() < 3 )
                continue;

            BOX2I bbox = outline.BBox();

            if( bbox.GetX() > rect.GetX() && bbox.GetRight() < rect.GetRight()
                    && bbox.GetY() > rect.GetY() && bbox.GetBottom() < rect.GetBottom() )
            {
                closed.push_back( &polygon );
                continue;
            }

            Path64 ring;
            ring.reserve( outline.PointCount() );

            for( const VECTOR2I& pt : outline.CPoints() )
                ring.emplace_back( pt.x, pt.y );

            if( !IsPositive( ring ) )
                std::reverse( ring.begin(), ring.end() );

            rings.push_back( std::move( ring ) );

            if( polygon.size() > 1 )
            {
                withHoles.push_back( { &polygon, Rect64( bbox.GetX(), bbox.GetY(), bbox.GetRight(),
                                                         bbox.GetBottom() ) } );
            }
        }
    }

    std::vector<STITCHED_OUTLINE> outlines;

    if( !rings.empty() )
    {
        Clipper64  merger;
        PolyTree64 tree;

        merger.PreserveCollinear( false );
        merger.AddSubject( rings );
        merger.Execute( ClipType::Union, FillRule::NonZero, tree );

        addStitched( tree, result, outlines );

        for( const OPEN_PART& part : withHoles )
        {
            // A part lies in one outline, which is rarely in doubt: only when its box is in
            // that of several outlines or in that of a hole that the merge made, in which
            // there may be another outline
            const STITCHED_OUTLINE* owner = nullptr;
            bool                    certain = true;

            for( const STITCHED_OUTLINE& candidate : outlines )
            {
                if( !candidate.bounds.Contains( part.bounds ) )
                    continue;

                if( owner )
                    certain = false;

                owner = &candidate;

                for( const Rect64& hole : candidate.holeBounds )
                {
                    if( hole.Contains( part.bounds ) )
                    {
                        certain = false;
                        break;
                    }
                }

                if( !certain )
                    break;
            }

            if( !certain )
            {
                const VECTOR2I& probe = ( *part.polygon )[1].CPoint( 0 );

                owner = nullptr;

                for( const STITCHED_OUTLINE& candidate : outlines )
                {
                    if( candidate.bounds.Contains( part.bounds )
                            && isInside( candidate, Point64( probe.x, probe.y ) ) )
                    {
                        owner = &candidate;
                        break;
                    }
                }
            }

            if( !owner )
            {
                // Can't happen, but a plain union is always right
                result.RemoveAllContours();

                for( const SHAPE_POLY_SET& partSet : aParts )
                    result.Append( partSet );

                result.Simplify();
                return result;
            }

            SHAPE_POLY_SET::POLYGON& target = result.Polygon( owner->polygon );

            target.insert( target.end(), part.polygon->begin() + 1, part.polygon->end() );
        }
    }

    for( const SHAPE_POLY_SET::POLYGON* polygon : closed )
        result.AddPolygon( *polygon );

    return result;
}
