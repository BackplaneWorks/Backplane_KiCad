#include "board_structure_view_item.h"

#include <board.h>
#include <board_structure.h>
#include <geometry/shape_poly_set.h>
#include <gal/graphics_abstraction_layer.h>
#include <gal/painter.h>
#include <layer_ids.h>
#include <render_settings.h>
#include <view/view.h>
#include <geometry/eda_angle.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <math/util.h>

namespace
{
constexpr int STRUCTURE_LAYER = LAYER_GP_OVERLAY;

SHAPE_POLY_SET polySet( const BOARD_STRUCTURE_POLYGON& aShape )
{
    SHAPE_POLY_SET result;
    if( aShape.outline.size() < 3 )
        return result;

    SHAPE_LINE_CHAIN outline;
    for( const VECTOR2I& point : aShape.outline ) outline.Append( point );
    outline.SetClosed( true );
    result.AddOutline( outline );

    for( const std::vector<VECTOR2I>& hole : aShape.holes )
    {
        SHAPE_LINE_CHAIN ring;
        for( const VECTOR2I& point : hole ) ring.Append( point );
        ring.SetClosed( true );
        result.AddHole( ring, 0 );
    }
    return result;
}

void drawShape( KIGFX::GAL* aGal, const BOARD_STRUCTURE_POLYGON& aShape,
                const KIGFX::COLOR4D& aColor, double aFillAlpha = 0.16, int aLineWidth = 120000 )
{
    SHAPE_POLY_SET poly = polySet( aShape );
    if( poly.IsEmpty() ) return;
    poly.CacheTriangulation();
    aGal->AdvanceDepth();
    aGal->SetFillColor( aColor.WithAlpha( aFillAlpha ) );
    aGal->SetStrokeColor( aColor.WithAlpha( 0.9 ) );
    aGal->SetIsFill( aFillAlpha > 0.0 );
    aGal->SetIsStroke( true );
    aGal->SetLineWidth( aLineWidth );
    aGal->DrawPolygon( poly );
}

/// Dashed closed outline; used for keepouts and coverlay extents so they read
/// differently from solid material areas.
void drawDashed( KIGFX::GAL* aGal, const std::vector<VECTOR2I>& aRing, const KIGFX::COLOR4D& aColor,
                 double aWidth, double aDash )
{
    aGal->AdvanceDepth();
    aGal->SetIsFill( true );
    aGal->SetIsStroke( true );
    aGal->SetFillColor( aColor );
    aGal->SetStrokeColor( aColor );
    for( size_t i = 0; i < aRing.size(); ++i )
    {
        const VECTOR2D a( aRing[i] );
        const VECTOR2D b( aRing[( i + 1 ) % aRing.size()] );
        const double   length = ( b - a ).EuclideanNorm();
        if( length <= 0 ) continue;
        const VECTOR2D dir = ( b - a ) / length;
        for( double t = 0; t < length; t += 2 * aDash )
            aGal->DrawSegment( a + dir * t, a + dir * std::min( length, t + aDash ), aWidth );
    }
}

/// 45 degree hatch clipped to a closed outline (even-odd scanline pairs).
void drawHatch( KIGFX::GAL* aGal, const std::vector<VECTOR2I>& aRing, const KIGFX::COLOR4D& aColor,
                double aPitch, double aWidth )
{
    if( aRing.size() < 3 ) return;
    BOX2I box( aRing.front(), VECTOR2I( 0, 0 ) );
    for( const VECTOR2I& p : aRing ) box.Merge( p );
    aGal->AdvanceDepth();
    aGal->SetIsFill( true );
    aGal->SetIsStroke( true );
    aGal->SetFillColor( aColor );
    aGal->SetStrokeColor( aColor );
    // Lines x - y = c sweep the box.
    const double cMin = double( box.GetLeft() ) - box.GetBottom();
    const double cMax = double( box.GetRight() ) - box.GetTop();
    for( double c = cMin + aPitch / 2; c < cMax; c += aPitch )
    {
        std::vector<double> xs;
        for( size_t i = 0; i < aRing.size(); ++i )
        {
            const VECTOR2D a( aRing[i] ), b( aRing[( i + 1 ) % aRing.size()] );
            const double fa = a.x - a.y - c, fb = b.x - b.y - c;
            if( ( fa < 0 ) != ( fb < 0 ) )
                xs.push_back( a.x + ( b.x - a.x ) * fa / ( fa - fb ) );
        }
        std::sort( xs.begin(), xs.end() );
        for( size_t k = 0; k + 1 < xs.size(); k += 2 )
            aGal->DrawSegment( VECTOR2D( xs[k], xs[k] - c ), VECTOR2D( xs[k + 1], xs[k + 1] - c ), aWidth );
    }
}

void drawLabel( KIGFX::GAL* aGal, KIGFX::VIEW* aView, const wxString& aText, const VECTOR2I& aPos,
                const KIGFX::COLOR4D& aColor, double aPixels = 10.0,
                GR_TEXT_H_ALIGN_T aJustify = GR_TEXT_H_ALIGN_LEFT )
{
    const int size = std::max( 450000, static_cast<int>( aView->ToWorld( aPixels ) ) );

    // Adapt label backing plate and ink contrast to the active canvas theme
    // (light or dark background) so labels stay crisp without clipping or glare.
    bool lightCanvas = false;
    if( aView && aView->GetPainter() && aView->GetPainter()->GetSettings() )
    {
        const KIGFX::COLOR4D bg = aView->GetPainter()->GetSettings()->GetBackgroundColor();
        lightCanvas = ( 0.2126 * bg.r + 0.7152 * bg.g + 0.0722 * bg.b ) > 0.5;
    }

    const double width = aText.length() * size * 0.62 + size * 0.5;
    const double height = size * 1.45;
    double       left = aPos.x - size * 0.25;
    if( aJustify == GR_TEXT_H_ALIGN_RIGHT )
        left = aPos.x - width + size * 0.25;
    else if( aJustify == GR_TEXT_H_ALIGN_CENTER )
        left = aPos.x - width / 2;
    aGal->AdvanceDepth();
    aGal->SetIsFill( true );
    aGal->SetIsStroke( lightCanvas );
    aGal->SetFillColor( lightCanvas ? KIGFX::COLOR4D( 0.96, 0.96, 0.98, 0.88 )
                                    : KIGFX::COLOR4D( 0.08, 0.08, 0.10, 0.84 ) );
    if( lightCanvas )
    {
        aGal->SetStrokeColor( KIGFX::COLOR4D( 0.35, 0.35, 0.40, 0.65 ) );
        aGal->SetLineWidth( 30000 );
    }
    aGal->DrawRectangle( VECTOR2D( left, aPos.y - height / 2 ), VECTOR2D( left + width, aPos.y + height / 2 ) );

    const KIGFX::COLOR4D textColor = lightCanvas
            ? KIGFX::COLOR4D( aColor.r * 0.55, aColor.g * 0.55, aColor.b * 0.55, 1.0 )
            : aColor;

    aGal->AdvanceDepth();
    aGal->SetIsFill( false );
    aGal->SetIsStroke( true );
    aGal->SetStrokeColor( textColor );
    aGal->SetGlyphSize( VECTOR2I( size, size ) );
    aGal->SetLineWidth( 80000 );
    aGal->SetHorizontalJustify( aJustify );
    aGal->SetVerticalJustify( GR_TEXT_V_ALIGN_CENTER );
    aGal->BitmapText( aText, aPos, ANGLE_HORIZONTAL );
}

}

BOARD_STRUCTURE_VIEW_ITEM::BOARD_STRUCTURE_VIEW_ITEM( BOARD* aBoard ) :
        EDA_ITEM( NOT_USED ), m_board( aBoard )
{
}

const BOX2I BOARD_STRUCTURE_VIEW_ITEM::ViewBBox() const
{
    BOX2I result;
    bool initialized = false;
    if( !m_board ) return result;
    auto addPoint = [&]( const VECTOR2I& aPoint )
    {
        if( !initialized ) { result.SetOrigin( aPoint ); result.SetEnd( aPoint ); initialized = true; }
        else result.Merge( aPoint );
    };
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();
    for( const auto& region : structure.regions ) for( const auto& point : region.shape.outline ) addPoint( point );
    for( const auto& stiffener : structure.stiffeners ) for( const auto& point : stiffener.shape.outline ) addPoint( point );
    for( const auto& bend : structure.bends ) { addPoint( bend.start ); addPoint( bend.end ); }
    for( const auto& boundary : structure.boundaries )
        for( const auto& point : boundary.polyline ) addPoint( point );
    return result;
}

void BOARD_STRUCTURE_VIEW_ITEM::ViewDraw( int aLayer, KIGFX::VIEW* aView ) const
{
    if( aLayer != STRUCTURE_LAYER || !m_board ) return;
    const BOARD_STRUCTURE& structure = m_board->GetBoardStructure();
    KIGFX::GAL* gal = aView->GetGAL();
    KIGFX::GAL_SCOPED_ATTRS attributes( *gal, KIGFX::GAL_SCOPED_ATTRS::ALL_ATTRS );
    const KIGFX::COLOR4D rigid( 0.95, 0.55, 0.12, 1.0 ), flex( 0.18, 0.75, 0.95, 1.0 );
    const KIGFX::COLOR4D stiffener( 0.72, 0.35, 0.95, 1.0 ), bendColor( 1.0, 0.9, 0.15, 1.0 );

    // Callout labels for construction features are stacked below their
    // parent region with a leader line, so they never overprint artwork.
    std::map<std::string, int> calloutSlots;
    struct CALLOUT
    {
        VECTOR2I          anchor;
        VECTOR2I          label;
        double            glyph;
        wxString          text;
        KIGFX::COLOR4D    color;
        GR_TEXT_H_ALIGN_T justify;
    };
    std::vector<CALLOUT> callouts;
    const int calloutPixels = 9;
    auto regionBox = [&]( const std::string& aRegionId, const BOARD_STRUCTURE_POLYGON& aFallback )
    {
        const BOARD_STRUCTURE_POLYGON* shape = &aFallback;
        for( const auto& region : structure.regions )
            if( region.id == aRegionId ) shape = &region.shape;
        BOX2I box( shape->outline.empty() ? VECTOR2I() : shape->outline.front(), VECTOR2I( 0, 0 ) );
        for( const VECTOR2I& p : shape->outline ) box.Merge( p );
        return box;
    };
    auto callout = [&]( const std::string& aRegionId, const BOARD_STRUCTURE_POLYGON& aShape, const wxString& aText,
                        const KIGFX::COLOR4D& aColor )
    {
        if( aShape.outline.empty() ) return;
        const BOX2I    parent = regionBox( aRegionId, aShape );
        BOX2I          item( aShape.outline.front(), VECTOR2I( 0, 0 ) );
        for( const VECTOR2I& p : aShape.outline ) item.Merge( p );
        const double   glyph = std::max( 450000.0, aView->ToWorld( calloutPixels ) );
        // Row 0 below a flex region is reserved for its bend labels.
        const bool hasBend = std::any_of( structure.bends.begin(), structure.bends.end(),
                                          [&]( const BOARD_STRUCTURE_BEND& b ) { return b.region_id == aRegionId; } );
        const int      slot = calloutSlots[aRegionId]++ + ( hasBend ? 1 : 0 );
        const VECTOR2I anchor( item.Centre().x, item.GetBottom() );
        const VECTOR2I label( anchor.x, parent.GetBottom() + KiROUND( glyph * ( 1.8 + 1.7 * slot ) ) );
        // Items in the right half of their region read leftwards so the label
        // stays over the board instead of running off its far edge.
        const bool rightHalf = anchor.x > parent.Centre().x;
        callouts.push_back( { anchor, label + VECTOR2I( KiROUND( glyph * ( rightHalf ? -0.3 : 0.3 ) ), 0 ), glyph,
                              aText, aColor, rightHalf ? GR_TEXT_H_ALIGN_RIGHT : GR_TEXT_H_ALIGN_LEFT } );
    };

    // All leaders first, then all labels on their plates, so no leader can
    // cross a label drawn before it.
    auto flushCallouts = [&]()
    {
        for( const CALLOUT& c : callouts )
        {
            gal->AdvanceDepth();
            gal->SetIsStroke( true );
            gal->SetStrokeColor( c.color.WithAlpha( 0.8 ) );
            gal->SetLineWidth( 40000 );
            gal->DrawLine( VECTOR2D( c.anchor ), VECTOR2D( c.anchor.x, c.label.y ) );
            gal->DrawCircle( VECTOR2D( c.anchor ), 120000 );
        }
        for( const CALLOUT& c : callouts )
            drawLabel( gal, aView, c.text, c.label, c.color, calloutPixels, c.justify );
        callouts.clear();
    };

    for( const auto& region : structure.regions )
    {
        const auto* stack = structure.StackForRegion( region );
        const bool isFlex = stack && stack->kind == BOARD_STRUCTURE_STACK_KIND::FLEX;
        if( m_visible[isFlex ? FLEX : RIGID] )
        {
            drawShape( gal, region.shape, isFlex ? flex : rigid );

            if( !region.shape.outline.empty() )
            {
                const BOX2I box = regionBox( region.id, region.shape );
                const int   labelSize = std::max( 700000, static_cast<int>( aView->ToWorld( 11.0 ) ) );
                // Rigid titles sit inside the island; narrow flex regions get
                // their title just above the region so the routing stays clear.
                const KIGFX::COLOR4D color = ( isFlex ? flex : rigid ).WithAlpha( 0.95 );
                const wxString       kind = isFlex ? wxT( "FLEX" ) : wxT( "RIGID" );
                wxString             spec = wxT( "[" ) + kind;
                if( stack )
                    spec += wxString::Format( wxT( " %s %.3f mm" ), wxString::FromUTF8( stack->name ),
                                              BOARD_STRUCTURE::StackThicknessMm( *stack ) );
                spec += wxT( "]" );

                if( isFlex )
                {
                    // Narrow flex regions: one line just above the region so
                    // the routing and bend zones stay readable.
                    drawLabel( gal, aView, wxString::FromUTF8( region.name ) + wxT( " " ) + spec,
                               VECTOR2I( box.GetX() + 300000, box.GetY() - labelSize ), color, 11.0 );
                }
                else
                {
                    // Rigid islands: name and stack on two lines inside the island.
                    const VECTOR2I first( box.GetX() + 900000, box.GetY() + 900000 );
                    drawLabel( gal, aView, wxString::FromUTF8( region.name ), first, color, 11.0 );
                    drawLabel( gal, aView, spec, first + VECTOR2I( 0, KiROUND( labelSize * 1.5 ) ), color, 11.0 );
                }
            }
        }
    }
    // Coverlay extents (dashed amber) with hatched openings (green), and
    // PSA / EMI films, drawn with the flex overlay.
    if( m_visible[FLEX] )
    {
        const KIGFX::COLOR4D coverlayColor( 0.95, 0.75, 0.10, 0.9 ), openingColor( 0.30, 1.0, 0.45, 1.0 );
        for( const auto& coverlay : structure.coverlays )
        {
            drawDashed( gal, coverlay.coverage.outline, coverlayColor, coverlay.top ? 70000 : 50000,
                        coverlay.top ? 700000 : 350000 );
            for( const auto& opening : coverlay.openings )
            {
                drawShape( gal, opening, openingColor, 0.22, 110000 );
                drawHatch( gal, opening.outline, openingColor.WithAlpha( 0.85 ), 500000, 50000 );
                callout( coverlay.region_id, opening,
                         wxString::Format( wxT( "Coverlay window %s (%s)" ), wxString::FromUTF8( coverlay.id ),
                                           coverlay.top ? wxT( "top" ) : wxT( "bottom" ) ),
                         openingColor );
            }
        }
        for( const auto& film : structure.films )
        {
            const bool psa = film.kind == BOARD_STRUCTURE_FILM_KIND::PSA;
            const KIGFX::COLOR4D color = psa ? KIGFX::COLOR4D( 0.40, 0.65, 1.0, 1.0 )
                                             : KIGFX::COLOR4D( 0.80, 0.82, 0.88, 1.0 );
            drawShape( gal, film.shape, color, 0.08, 60000 );
            callout( film.region_id, film.shape,
                     wxString::Format( wxT( "%s %s %.3f mm (%s)" ), psa ? wxT( "PSA" ) : wxT( "EMI film" ),
                                       wxString::FromUTF8( film.material ), film.thickness_nm * 1e-6,
                                       film.top ? wxT( "top" ) : wxT( "bottom" ) ),
                     color );
        }
    }

    if( m_visible[STIFFENER] )
        for( const auto& item : structure.stiffeners )
            if( m_visible[item.top ? F_STIFFENER : B_STIFFENER] )
            {
                const KIGFX::COLOR4D color = item.top ? stiffener : KIGFX::COLOR4D( 0.95, 0.38, 0.68, 1.0 );
                drawShape( gal, item.shape, color );
                callout( item.region_id, item.shape,
                         wxString::Format( wxT( "Stiffener %s %s %.3f mm (%s)" ), wxString::FromUTF8( item.id ),
                                           wxString::FromUTF8( item.material ), item.thickness_nm * 1e-6,
                                           item.top ? wxT( "top" ) : wxT( "bottom" ) ),
                         color );
            }

    flushCallouts();

    if( m_visible[BOUNDARY] )
    {
        const KIGFX::COLOR4D color( 0.15, 0.85, 0.85, 1.0 );
        gal->AdvanceDepth();
        gal->SetIsFill( true );
        gal->SetIsStroke( true );
        gal->SetFillColor( color );
        gal->SetStrokeColor( color );
        gal->SetLineWidth( 180000 );
        for( const auto& boundary : structure.boundaries )
            for( size_t i = 1; i < boundary.polyline.size(); ++i )
                gal->DrawSegment( VECTOR2D( boundary.polyline[i - 1] ),
                                  VECTOR2D( boundary.polyline[i] ), 180000 );
    }

    if( !m_visible[BEND] ) return;

    // Bend zones: the developed strip (shaded) and the configured keepout.
    for( const auto& item : structure.bends )
    {
        BOARD_STRUCTURE_POLYGON strip;
        if( !structure.BendStrip( item, strip ) ) continue;
        drawShape( gal, strip, bendColor, 0.28, 60000 );
        SHAPE_POLY_SET keepout = polySet( strip );
        const int margin = KiROUND( structure.rules.bend_keepout_mm * 1e6 );
        if( margin > 0 )
        {
            keepout.Inflate( margin, CORNER_STRATEGY::CHAMFER_ALL_CORNERS, 5000 );
            if( keepout.OutlineCount() )
            {
                std::vector<VECTOR2I> ring;
                for( const VECTOR2I& p : keepout.COutline( 0 ).CPoints() ) ring.push_back( p );
                drawDashed( gal, ring, bendColor.WithAlpha( 0.7 ), 40000, 300000 );
            }
        }
    }

    gal->AdvanceDepth();
    gal->SetIsFill( true ); gal->SetFillColor( bendColor );
    gal->SetIsStroke( true ); gal->SetStrokeColor( bendColor ); gal->SetLineWidth( 180000 );
    for( const auto& item : structure.bends )
    {
        gal->DrawSegment( VECTOR2D( item.start.x, item.start.y ),
                          VECTOR2D( item.end.x, item.end.y ), 180000 );
        const VECTOR2D delta( item.end.x - item.start.x, item.end.y - item.start.y );
        const double length = std::hypot( delta.x, delta.y );
        if( length <= 1.0 ) continue;
        const VECTOR2D unit = delta / length, normal( -unit.y, unit.x );
        const VECTOR2D tip( item.start.x + delta.x * 0.55, item.start.y + delta.y * 0.55 );
        constexpr double arrowLength = 1000000.0, arrowWidth = 400000.0;
        const VECTOR2I left( tip.x - unit.x * arrowLength + normal.x * arrowWidth,
                             tip.y - unit.y * arrowLength + normal.y * arrowWidth );
        const VECTOR2I right( tip.x - unit.x * arrowLength - normal.x * arrowWidth,
                              tip.y - unit.y * arrowLength - normal.y * arrowWidth );
        gal->DrawSegment( VECTOR2D( tip.x, tip.y ), VECTOR2D( left.x, left.y ), 180000 );
        gal->DrawSegment( VECTOR2D( tip.x, tip.y ), VECTOR2D( right.x, right.y ), 180000 );

        // The perpendicular arrow identifies which side of the axis moves.
        const double side = item.moving_side_left ? 1.0 : -1.0;
        const VECTOR2D sideTip( item.start.x + delta.x * 0.5 + normal.x * side * 1600000.0,
                                item.start.y + delta.y * 0.5 + normal.y * side * 1600000.0 );
        const VECTOR2D sideBase( item.start.x + delta.x * 0.5,
                                 item.start.y + delta.y * 0.5 );
        const VECTOR2D sideUnit( normal.x * side, normal.y * side );
        const VECTOR2D sideLeft( sideTip.x - sideUnit.x * 450000.0 + unit.x * 250000.0,
                                 sideTip.y - sideUnit.y * 450000.0 + unit.y * 250000.0 );
        const VECTOR2D sideRight( sideTip.x - sideUnit.x * 450000.0 - unit.x * 250000.0,
                                  sideTip.y - sideUnit.y * 450000.0 - unit.y * 250000.0 );
        gal->DrawSegment( sideBase, sideTip, 180000 );
        gal->DrawSegment( sideTip, sideLeft, 180000 );
        gal->DrawSegment( sideTip, sideRight, 180000 );

        // Label beyond the start of the bend line, clear of the routed area.
        const wxString bendLabel = wxString::FromUTF8( item.id )
                                  + wxString::Format( wxS( " %+.0f\u00B0 R%.1f #%d" ),
                                                      item.angle_degrees, item.inner_radius_mm, item.sequence );
        // Same row as the first callout row below the region (row 0).
        const double   calloutGlyph = std::max( 450000.0, aView->ToWorld( 9 ) );
        const VECTOR2D labelAnchor = VECTOR2D( item.start ) - unit * ( calloutGlyph * 1.8 );
        drawLabel( gal, aView, bendLabel, VECTOR2I( labelAnchor ), bendColor, 10.0, GR_TEXT_H_ALIGN_CENTER );
    }
}

std::vector<int> BOARD_STRUCTURE_VIEW_ITEM::ViewGetLayers() const { return { STRUCTURE_LAYER }; }
void BOARD_STRUCTURE_VIEW_ITEM::SetVisible( int aCategory, bool aVisible )
{ if( aCategory >= 0 && aCategory < CATEGORY_COUNT ) m_visible[aCategory] = aVisible; }
bool BOARD_STRUCTURE_VIEW_ITEM::IsVisible( int aCategory ) const
{ return aCategory >= 0 && aCategory < CATEGORY_COUNT && m_visible[aCategory]; }
