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

#include <vector>

#include <clipper2/clipper.h>

#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>


struct POLY_RECT_CLIPPER::IMPL
{
    Clipper2Lib::Paths64             paths;
    std::vector<Clipper2Lib::Rect64> bounds;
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

            m_impl->bounds.push_back( Clipper2Lib::GetBounds( path ) );
            m_impl->paths.push_back( std::move( path ) );
        }
    }
}


POLY_RECT_CLIPPER::~POLY_RECT_CLIPPER() = default;


static SHAPE_LINE_CHAIN toChain( const Clipper2Lib::Path64& aPath )
{
    SHAPE_LINE_CHAIN chain;

    chain.ReservePoints( aPath.size() );

    for( const Clipper2Lib::Point64& pt : aPath )
        chain.Append( (int) pt.x, (int) pt.y );

    chain.SetClosed( true );
    return chain;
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

        // A path that leaves the rectangle comes back as one or more paths that follow its
        // border instead, over each other where several of them do
        for( Clipper2Lib::Path64& piece : rectClip.Execute( Clipper2Lib::Paths64{ m_impl->paths[ii] } ) )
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
