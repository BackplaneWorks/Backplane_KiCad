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


#ifndef SKETCH_ROUTE_OVERLAY_H
#define SKETCH_ROUTE_OVERLAY_H

#include <vector>

#include <wx/arrstr.h>

#include <eda_item.h>
#include <gal/color4d.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>

/**
 * What the Sketch Route tool draws over the board while the user works: the connections picked
 * so far, the stroke that is picking more, the guide as a ribbon as wide as the bundle will be,
 * the connections the last attempt left unrouted, and a few lines of text beside the pointer.
 *
 * The tool owns one, sets what changed and asks the view to update it.
 */
class SKETCH_ROUTE_OVERLAY : public EDA_ITEM
{
public:
    struct LINK
    {
        VECTOR2I m_a;
        VECTOR2I m_b;
    };

    SKETCH_ROUTE_OVERLAY();

    void SetPicked( std::vector<LINK> aLinks ) { m_picked = std::move( aLinks ); }
    void SetFailed( std::vector<LINK> aLinks ) { m_failed = std::move( aLinks ); }
    void SetPickStroke( std::vector<VECTOR2I> aStroke ) { m_pickStroke = std::move( aStroke ); }

    /// The guide and half the ribbon's width; an empty guide shows none
    void SetGuide( const SHAPE_LINE_CHAIN& aGuide, int aHalfWidth );

    void SetRibbonColor( const KIGFX::COLOR4D& aColor ) { m_ribbonColor = aColor; }

    void SetHud( const wxArrayString& aLines, const VECTOR2I& aCursor )
    {
        m_hud = aLines;
        m_cursor = aCursor;
    }

    const BOX2I ViewBBox() const override;
    std::vector<int> ViewGetLayers() const override;
    void ViewDraw( int aLayer, KIGFX::VIEW* aView ) const override;

    wxString GetClass() const override { return wxT( "SKETCH_ROUTE_OVERLAY" ); }

#if defined( DEBUG )
    void Show( int aNestLevel, std::ostream& aStream ) const override {}
#endif

private:
    std::vector<LINK>     m_picked;
    std::vector<LINK>     m_failed;
    std::vector<VECTOR2I> m_pickStroke;
    SHAPE_LINE_CHAIN      m_guide;
    SHAPE_POLY_SET        m_ribbon;
    KIGFX::COLOR4D        m_ribbonColor;
    wxArrayString         m_hud;
    VECTOR2I              m_cursor;
};

#endif // SKETCH_ROUTE_OVERLAY_H
