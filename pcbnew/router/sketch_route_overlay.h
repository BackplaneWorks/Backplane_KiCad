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

#include <wx/string.h>

#include <eda_item.h>
#include <gal/color4d.h>
#include <geometry/seg.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>

/**
 * What the Sketch Route tool draws over the board while the user works, one look for each step:
 * the connections picked (yellow, a dot on each pad), the guide (a white line with an arrow, in
 * a band as wide as the bundle of tracks), and the routes on offer (lit up, so they stand apart
 * from the copper that is there already).  Lines have a dark edge, to read on any board.  One
 * short line of text goes beside the pointer.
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

    /// A track of the routes on offer
    struct TRACK
    {
        SEG m_seg;
        int m_width;
    };

    /// A via of the routes on offer
    struct VIA
    {
        VECTOR2I m_pos;
        int      m_diameter;
    };

    SKETCH_ROUTE_OVERLAY();

    void SetPicked( std::vector<LINK> aLinks ) { m_picked = std::move( aLinks ); }
    void SetFailed( std::vector<LINK> aLinks ) { m_failed = std::move( aLinks ); }
    void SetPickStroke( std::vector<VECTOR2I> aStroke ) { m_pickStroke = std::move( aStroke ); }

    /**
     * The guide and half the width of the band around it; an empty guide shows none.
     *
     * @param aMuted draws the guide as a faint line only, as when the routes along it are on show
     */
    void SetGuide( const SHAPE_LINE_CHAIN& aGuide, int aHalfWidth, bool aMuted = false );

    /// The routes on offer, to light up; empty when there are none
    void SetPreview( std::vector<TRACK> aTracks, std::vector<VIA> aVias )
    {
        m_previewTracks = std::move( aTracks );
        m_previewVias = std::move( aVias );
    }

    void SetRibbonColor( const KIGFX::COLOR4D& aColor ) { m_ribbonColor = aColor; }

    /// The one line beside the pointer; keep it to a few words
    void SetHud( const wxString& aLine, const VECTOR2I& aCursor )
    {
        m_hud = aLine;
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
    bool                  m_guideMuted;
    std::vector<TRACK>    m_previewTracks;
    std::vector<VIA>      m_previewVias;
    wxString              m_hud;
    VECTOR2I              m_cursor;
};

#endif // SKETCH_ROUTE_OVERLAY_H
