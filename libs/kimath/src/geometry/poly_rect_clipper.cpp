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
#include <cmath>
#include <map>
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
using Clipper2Lib::Path64;
using Clipper2Lib::Paths64;
using Clipper2Lib::Point64;
using Clipper2Lib::Rect64;


/// An outline of the stitched set, with the holes that the stitching made in it
struct STITCHED_OUTLINE
{
    const Path64*              ring;
    Rect64                     bounds;
    double                     area;
    int                        polygon;
    std::vector<const Path64*> holes;
    std::vector<Rect64>        holeBounds;
};


bool isInside( const STITCHED_OUTLINE& aOutline, const Point64& aPoint )
{
    using namespace Clipper2Lib;

    if( PointInPolygon( aPoint, *aOutline.ring ) == PointInPolygonResult::IsOutside )
        return false;

    for( size_t ii = 0; ii < aOutline.holes.size(); ++ii )
    {
        if( aOutline.holeBounds[ii].Contains( aPoint )
                && PointInPolygon( aPoint, *aOutline.holes[ii] ) == PointInPolygonResult::IsInside )
        {
            return false;
        }
    }

    return true;
}


/**
 * Merges rings that only meet along the borders of their rectangles.
 *
 * The rings don't overlap, so all that a union of them does is take away the stretches of
 * border that have a ring on either side, and join what is left where those stretches ended.
 * A ring runs along the border of its rectangle in one direction and the ring on the other
 * side of that border runs the other way, so on each border line the stretches to take away
 * are the ones that are covered in both directions.  That is a sort of the few points on the
 * line, where a sweep over all of the rings looks at every edge they have and keeps most of
 * them in its list of active edges for most of the way.
 */
class RING_STITCHER
{
public:
    /**
     * @param aRing is a ring within \a aRect, with a positive area and no repeated points.
     */
    void AddRing( const Path64& aRing, const Rect64& aRect )
    {
        const size_t n = aRing.size();

        auto onBorder =
                [&]( const Point64& a, const Point64& b, bool& aVertical )
                {
                    if( a.x == b.x && ( a.x == aRect.left || a.x == aRect.right ) )
                    {
                        aVertical = true;
                        return true;
                    }

                    if( a.y == b.y && ( a.y == aRect.top || a.y == aRect.bottom ) )
                    {
                        aVertical = false;
                        return true;
                    }

                    return false;
                };

        std::vector<char> border( n );
        size_t            count = 0;
        bool              vertical = false;

        for( size_t ii = 0; ii < n; ++ii )
        {
            border[ii] = onBorder( aRing[ii], aRing[( ii + 1 ) % n], vertical );
            count += border[ii];
        }

        if( count == 0 )
        {
            m_rings.push_back( aRing );
            return;
        }

        // Start with the first edge that leaves the border, so that no stretch wraps around
        size_t first = 0;

        if( count < n )
        {
            while( !( border[first] && !border[( first + 1 ) % n] ) )
                first++;

            first = ( first + 1 ) % n;
        }

        bool open = false;

        for( size_t kk = 0; kk < n; ++kk )
        {
            const Point64& a = aRing[( first + kk ) % n];
            const Point64& b = aRing[( first + kk + 1 ) % n];

            if( onBorder( a, b, vertical ) )
            {
                open = false;

                if( vertical )
                    m_borders[{ true, a.x }].push_back( { a.y, b.y } );
                else
                    m_borders[{ false, a.y }].push_back( { a.x, b.x } );
            }
            else
            {
                if( !open )
                {
                    m_stretches.emplace_back();
                    m_stretches.back().points.push_back( a );
                    open = true;
                }

                m_stretches.back().points.push_back( b );
            }
        }
    }

    /**
     * @param aRings takes the merged rings: positive ones for outlines, negative ones for holes.
     * @return false if the rings were not what they should be, and a union has to sort it out.
     */
    bool Stitch( Paths64& aRings )
    {
        if( !cancelBorders() )
            return false;

        struct START
        {
            int64_t x;
            int64_t y;
            int     stretch;

            bool operator<( const START& aOther ) const
            {
                return x != aOther.x ? x < aOther.x : y < aOther.y;
            }
        };

        std::vector<START> starts;

        starts.reserve( m_stretches.size() );

        for( size_t ii = 0; ii < m_stretches.size(); ++ii )
        {
            const Point64& pt = m_stretches[ii].points.front();

            starts.push_back( { pt.x, pt.y, (int) ii } );
        }

        std::sort( starts.begin(), starts.end() );

        for( size_t first = 0; first < m_stretches.size(); ++first )
        {
            if( m_stretches[first].used )
                continue;

            Path64 ring;
            size_t current = first;

            for( ;; )
            {
                STRETCH& stretch = m_stretches[current];

                stretch.used = true;
                ring.insert( ring.end(), stretch.points.begin(), stretch.points.end() - 1 );

                const Point64& end = stretch.points.back();
                const Point64& before = stretch.points[stretch.points.size() - 2];

                // Where rings touch there is more than one way to go on.  Copper is on the
                // left, so the sharpest turn to the left stays with the copper that this
                // stretch runs along and keeps what only touches it apart.
                int    next = -1;
                double nextTurn = 0.0;

                for( auto it = std::lower_bound( starts.begin(), starts.end(), START{ end.x, end.y, 0 } );
                     it != starts.end() && it->x == end.x && it->y == end.y; ++it )
                {
                    if( m_stretches[it->stretch].used && it->stretch != (int) first )
                        continue;

                    const Point64& after = m_stretches[it->stretch].points[1];

                    double backX = before.x - end.x;
                    double backY = before.y - end.y;
                    double onX = after.x - end.x;
                    double onY = after.y - end.y;
                    double angle = std::atan2( backX * onY - backY * onX, backX * onX + backY * onY );
                    double turn = angle < 0.0 ? -angle : 2.0 * M_PI - angle;

                    if( next < 0 || turn < nextTurn )
                    {
                        next = it->stretch;
                        nextTurn = turn;
                    }
                }

                if( next < 0 )
                    return false;

                if( next == (int) first )
                    break;

                current = next;
            }

            m_rings.push_back( std::move( ring ) );
        }

        for( Path64& ring : m_rings )
        {
            tidy( ring );

            if( ring.size() >= 3 )
                aRings.push_back( std::move( ring ) );
        }

        return true;
    }

private:
    /// A part of the boundary that runs from its first point to its last
    struct STRETCH
    {
        Path64 points;
        bool   used = false;
    };

    /// An edge on a border line, by where it starts and ends along that line
    struct BORDER_EDGE
    {
        int64_t from;
        int64_t to;
    };

    /**
     * Leaves the parts of each border line that have a ring on one side only.
     */
    bool cancelBorders()
    {
        struct EVENT
        {
            int64_t at;
            int     up;
            int     down;
        };

        std::vector<EVENT> events;

        for( const auto& [line, edges] : m_borders )
        {
            const bool    vertical = line.first;
            const int64_t where = line.second;

            events.clear();
            events.reserve( 2 * edges.size() );

            for( const BORDER_EDGE& edge : edges )
            {
                if( edge.from < edge.to )
                {
                    events.push_back( { edge.from, 1, 0 } );
                    events.push_back( { edge.to, -1, 0 } );
                }
                else if( edge.to < edge.from )
                {
                    events.push_back( { edge.to, 0, 1 } );
                    events.push_back( { edge.from, 0, -1 } );
                }
            }

            std::sort( events.begin(), events.end(),
                       []( const EVENT& a, const EVENT& b )
                       {
                           return a.at < b.at;
                       } );

            int up = 0;
            int down = 0;

            for( size_t ii = 0; ii < events.size(); )
            {
                const int64_t at = events[ii].at;

                for( ; ii < events.size() && events[ii].at == at; ++ii )
                {
                    up += events[ii].up;
                    down += events[ii].down;
                }

                if( ii == events.size() || up == down )
                    continue;

                // Two rings on the same side of a border overlap each other
                if( std::abs( up - down ) > 1 )
                    return false;

                int64_t from = at;
                int64_t to = events[ii].at;

                if( down > up )
                    std::swap( from, to );

                m_stretches.emplace_back();

                if( vertical )
                    m_stretches.back().points = { Point64( where, from ), Point64( where, to ) };
                else
                    m_stretches.back().points = { Point64( from, where ), Point64( to, where ) };
            }
        }

        return true;
    }

    /**
     * Drops the points that a ring doesn't turn at, which are the ones where it was cut.
     */
    static void tidy( Path64& aRing )
    {
        using Clipper2Lib::IsCollinear;

        Path64 ring;

        ring.reserve( aRing.size() );

        for( const Point64& pt : aRing )
        {
            while( ring.size() >= 2 && IsCollinear( ring[ring.size() - 2], ring.back(), pt ) )
                ring.pop_back();

            if( ring.empty() || ring.back() != pt )
                ring.push_back( pt );
        }

        // And the same across where the ring happens to start
        for( bool changed = true; changed && ring.size() >= 3; )
        {
            changed = true;

            if( ring.front() == ring.back()
                    || IsCollinear( ring[ring.size() - 2], ring.back(), ring.front() ) )
            {
                ring.pop_back();
            }
            else if( IsCollinear( ring.back(), ring.front(), ring[1] ) )
            {
                ring.erase( ring.begin() );
            }
            else
            {
                changed = false;
            }
        }

        if( ring.size() < 3 )
            ring.clear();

        aRing = std::move( ring );
    }

    std::map<std::pair<bool, int64_t>, std::vector<BORDER_EDGE>> m_borders;
    std::vector<STRETCH>                                         m_stretches;
    Paths64                                                      m_rings;
};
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
    RING_STITCHER          stitcher;
    std::vector<OPEN_PART> withHoles;

    std::vector<const SHAPE_POLY_SET::POLYGON*> closed;

    // Can't happen, but a plain union is always right
    auto byUnion =
            [&]()
            {
                result.RemoveAllContours();

                for( const SHAPE_POLY_SET& partSet : aParts )
                    result.Append( partSet );

                result.Simplify();
                return result;
            };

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
            {
                if( ring.empty() || ring.back() != Point64( pt.x, pt.y ) )
                    ring.emplace_back( pt.x, pt.y );
            }

            while( ring.size() > 1 && ring.front() == ring.back() )
                ring.pop_back();

            if( ring.size() < 3 )
                continue;

            if( !IsPositive( ring ) )
                std::reverse( ring.begin(), ring.end() );

            stitcher.AddRing( ring, Rect64( rect.GetX(), rect.GetY(), rect.GetRight(), rect.GetBottom() ) );

            if( polygon.size() > 1 )
            {
                withHoles.push_back( { &polygon, Rect64( bbox.GetX(), bbox.GetY(), bbox.GetRight(),
                                                         bbox.GetBottom() ) } );
            }
        }
    }

    Paths64 rings;

    if( !stitcher.Stitch( rings ) )
        return byUnion();

    std::vector<STITCHED_OUTLINE> outlines;
    std::vector<const Path64*>    holes;

    outlines.reserve( rings.size() );

    for( const Path64& ring : rings )
    {
        double area = Area( ring );

        if( area > 0.0 )
            outlines.push_back( { &ring, GetBounds( ring ), area, result.AddOutline( toChain( ring ) ), {}, {} } );
        else if( area < 0.0 )
            holes.push_back( &ring );
    }

    // A hole that the stitching closed is in the smallest outline around it, which is rarely
    // in doubt
    for( const Path64* hole : holes )
    {
        Rect64            bounds = GetBounds( *hole );
        STITCHED_OUTLINE* owner = nullptr;
        int               candidates = 0;

        for( STITCHED_OUTLINE& candidate : outlines )
        {
            if( candidate.bounds.Contains( bounds ) )
            {
                owner = &candidate;
                candidates++;
            }
        }

        if( candidates > 1 )
        {
            owner = nullptr;

            for( const Point64& probe : *hole )
            {
                STITCHED_OUTLINE* inner = nullptr;
                bool              onEdge = false;

                for( STITCHED_OUTLINE& candidate : outlines )
                {
                    if( !candidate.bounds.Contains( bounds ) )
                        continue;

                    PointInPolygonResult where = PointInPolygon( probe, *candidate.ring );

                    if( where == PointInPolygonResult::IsOn )
                    {
                        onEdge = true;
                        break;
                    }

                    if( where == PointInPolygonResult::IsInside && ( !inner || candidate.area < inner->area ) )
                        inner = &candidate;
                }

                if( !onEdge )
                {
                    owner = inner;
                    break;
                }
            }
        }

        if( !owner )
            return byUnion();

        result.AddHole( toChain( *hole ), owner->polygon );
        owner->holes.push_back( hole );
        owner->holeBounds.push_back( bounds );
    }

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
            return byUnion();

        SHAPE_POLY_SET::POLYGON& target = result.Polygon( owner->polygon );

        target.insert( target.end(), part.polygon->begin() + 1, part.polygon->end() );
    }

    for( const SHAPE_POLY_SET::POLYGON* polygon : closed )
        result.AddPolygon( *polygon );

    return result;
}
