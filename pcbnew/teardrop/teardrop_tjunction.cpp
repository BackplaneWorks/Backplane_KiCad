/*
 * This program source code file is part of KiCad, a free EDA CAD application.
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

/*
 * T-junction teardrops (TARGET_TJUNCTION): a fillet in each inside corner where a track (the
 * stem) ends on another track of the same net (the crossing track).
 *
 *            |     |
 *            | stem|          L: up the stem, from the edge of the crossing track
 *       .---'|     |'---.     W: the whole span along the crossing track, centred on the stem
 *   ===' A   |     |   B '=== crossing track (width w)
 *   ================================
 */

#include <board.h>
#include <board_commit.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <geometry/seg.h>
#include <pad.h>
#include <pcb_track.h>
#include <zone.h>

#include "teardrop.h"

#include <algorithm>
#include <cmath>


namespace
{

// Below this angle between stem and crossing track (about 25 degrees) the corner is a sliver
// with no room for a fillet; a stem that close to in line is a bend, not a T.
constexpr double MIN_SIN_ANGLE = 0.42;

// Two tracks run on in line through a junction when their directions are within ~25 degrees
// of opposite.
constexpr double IN_LINE_COS = -0.9;

// A fillet that has to shrink below this share of its size to fit is left out.
constexpr double MIN_FILLET_SCALE = 0.25;


VECTOR2D unit( const VECTOR2D& aVec )
{
    double len = aVec.EuclideanNorm();
    return len > 0 ? aVec / len : VECTOR2D( 0, 0 );
}


double cross( const VECTOR2D& a, const VECTOR2D& b )
{
    return a.x * b.y - a.y * b.x;
}


VECTOR2I toInt( const VECTOR2D& aPt )
{
    return VECTOR2I( KiROUND( aPt.x ), KiROUND( aPt.y ) );
}


// A straight piece of copper leaving the junction: its track, the way it goes and how farEnd.
struct ARM
{
    PCB_TRACK* track;
    VECTOR2D   dir;
    int        reach;
};

} // namespace


bool TEARDROP_MANAGER::ComputeTJunctionFillet( const TEARDROP_PARAMETERS& aParams,
                                               const TJUNCTION_CORNER& aCorner, double aScale,
                                               int aMaxError, std::vector<VECTOR2I>& aPoints )
{
    aPoints.clear();

    const VECTOR2D s = unit( aCorner.stemDir );
    const VECTOR2D c = unit( aCorner.crossDir );
    const double   sinAngle = std::abs( cross( s, c ) );

    if( sinAngle < MIN_SIN_ANGLE || aCorner.stemHalfWidth <= 0 || aCorner.crossHalfWidth <= 0 )
        return false;

    // The edges facing into this corner: the stem edge on the crossing track's side, and the
    // crossing track edge on the stem's side.
    const VECTOR2D ns = unit( c - s * ( c.Dot( s ) ) );
    const VECTOR2D nc = unit( s - c * ( s.Dot( c ) ) );
    const double   hs = aCorner.stemHalfWidth;
    const double   hc = aCorner.crossHalfWidth;
    const VECTOR2D p( aCorner.junction );

    // Q, the corner, is where the edges meet: p + ns*hs + s*t == p + nc*hc + c*u
    const VECTOR2D rhs = nc * hc - ns * hs;
    const double   det = cross( s, c * -1.0 );

    if( std::abs( det ) < 1e-9 )
        return false;

    const double t = cross( rhs, c * -1.0 ) / det;   // along the stem, from p
    const double u = cross( s, rhs ) / det;          // along the crossing track, from p

    if( t <= 0 || u <= 0 )
        return false;

    const VECTOR2D q = p + ns * hs + s * t;

    // The sizes asked for, from the crossing track width (w)
    const double w = 2.0 * hc;
    double       length = w * aParams.m_BestLengthRatio;
    double       span = w * aParams.m_BestWidthRatio;

    if( aParams.m_TdMaxLen > 0 )
        length = std::min( length, (double) aParams.m_TdMaxLen );

    if( aParams.m_TdMaxWidth > 0 )
        span = std::min( span, (double) aParams.m_TdMaxWidth );

    // Along the crossing track W/2 is measured from the stem centreline; q sits u along it.
    double alongStem = length * aScale;
    double alongCross = ( span / 2.0 - u ) * aScale;

    // Stay on copper: the fillet ends no further out than each track goes, less a little so
    // its flank meets the track edge rather than the track's end cap.
    alongStem = std::min( alongStem, aCorner.stemReach - t - hs );
    alongCross = std::min( alongCross, aCorner.crossReach - u - hc );

    // Too small to be worth a zone (and to survive the zone's minimum thickness)
    const double smallest = std::max( 0.1 * hs, (double) pcbIUScale.mmToIU( 0.01 ) );

    if( alongStem < smallest || alongCross < smallest )
        return false;

    const VECTOR2D a = q + s * alongStem;     // on the stem edge
    const VECTOR2D b = q + c * alongCross;    // on the crossing track edge

    // The outline runs over the copper of both tracks (to their centrelines) so the fillet
    // joins them, then out along the stem edge, round the flank and back along the crossing
    // edge.
    aPoints.push_back( toInt( p ) );
    aPoints.push_back( toInt( p + s * ( t + alongStem ) ) );
    aPoints.push_back( toInt( a ) );

    if( aParams.m_CurvedEdges )
    {
        // A quadratic Bezier with q as its control point is tangent to the stem edge at a and
        // to the crossing edge at b, so the flank meets both tracks smoothly.
        const double chord = ( b - a ).EuclideanNorm();
        int          segs = std::clamp( (int) std::ceil( std::sqrt( chord / std::max( aMaxError, 1 ) ) ),
                                        4, 32 );

        for( int ii = 1; ii < segs; ++ii )
        {
            double   k = (double) ii / segs;
            VECTOR2D pt = a * ( ( 1 - k ) * ( 1 - k ) ) + q * ( 2 * k * ( 1 - k ) ) + b * ( k * k );
            aPoints.push_back( toInt( pt ) );
        }
    }

    aPoints.push_back( toInt( b ) );
    aPoints.push_back( toInt( p + c * ( u + alongCross ) ) );

    return true;
}


void TEARDROP_MANAGER::AddTeardropsOnTJunctions( BOARD_COMMIT& aCommit,
                                                 const std::set<PCB_TRACK*>* aTracks,
                                                 bool aForceFullUpdate, bool aSetPriorities )
{
    const TEARDROP_PARAMETERS& params = *m_prmsList->GetParameters( TARGET_TJUNCTION );

    if( !params.m_Enabled )
        return;

    if( m_tolerance <= 0 )
        m_tolerance = pcbIUScale.mmToIU( 0.01 );

    std::shared_ptr<CONNECTIVITY_DATA> connectivity = m_board->GetConnectivity();
    const int                          maxError = m_board->GetDesignSettings().m_MaxError;

    auto changed =
            [&]( PCB_TRACK* aTrack ) -> bool
            {
                return aForceFullUpdate || ( aTracks && aTracks->contains( aTrack ) );
            };

    for( auto& [index, group] : m_trackLookupList.GetBuffer() )
    {
        // A T needs a stem and something to meet
        if( group.size() < 2 )
            continue;

        std::vector<PCB_TRACK*> straight;

        for( PCB_TRACK* track : group )
        {
            if( track->Type() == PCB_TRACE_T && track->GetLength() > 0 )
                straight.push_back( track );
        }

        // An order no edit or reload changes, as teardrops of different nets shrink to fit
        std::sort( straight.begin(), straight.end(),
                   []( const PCB_TRACK* a, const PCB_TRACK* b ) { return a->m_Uuid < b->m_Uuid; } );

        for( PCB_TRACK* stem : straight )
        {
            for( const VECTOR2I& end : { stem->GetStart(), stem->GetEnd() } )
            {
                const VECTOR2I farEnd = end == stem->GetStart() ? stem->GetEnd() : stem->GetStart();

                // Pads and vias have their own teardrops; a junction on one is theirs.
                std::vector<PAD*>     pads;
                std::vector<PCB_VIA*> vias;
                bool                  onPadOrVia = false;

                connectivity->GetConnectedPadsAndVias( stem, &pads, &vias );

                for( PAD* pad : pads )
                    onPadOrVia |= pad->HitTest( end, 0, stem->GetLayer() );

                for( PCB_VIA* via : vias )
                    onPadOrVia |= via->HitTest( end );

                if( onPadOrVia )
                    continue;

                const SEG stemAxis( farEnd, end );

                // The copper leaving the junction, other than the stem: tracks ending at it, and
                // a track running through it, which leaves both ways.
                std::vector<ARM> arms;
                VECTOR2I         junction = end;
                bool             through = false;

                for( PCB_TRACK* other : straight )
                {
                    if( other == stem )
                        continue;

                    const SEG axis( other->GetStart(), other->GetEnd() );

                    if( ( other->GetStart() - end ).EuclideanNorm() <= m_tolerance )
                    {
                        arms.push_back( { other, unit( VECTOR2D( other->GetEnd() - other->GetStart() ) ),
                                          KiROUND( other->GetLength() ) } );
                    }
                    else if( ( other->GetEnd() - end ).EuclideanNorm() <= m_tolerance )
                    {
                        arms.push_back( { other, unit( VECTOR2D( other->GetStart() - other->GetEnd() ) ),
                                          KiROUND( other->GetLength() ) } );
                    }
                    else if( axis.Distance( end ) <= other->GetWidth() / 2 )
                    {
                        // The stem ends on this track's copper; the junction is where the
                        // centrelines meet, which must be well inside the track.
                        OPT_VECTOR2I meet = stemAxis.IntersectLines( axis );

                        if( !meet || axis.Distance( *meet ) > m_tolerance
                                || ( *meet - end ).EuclideanNorm() > other->GetWidth() / 2 + m_tolerance )
                        {
                            continue;
                        }

                        int toStart = KiROUND( ( *meet - other->GetStart() ).EuclideanNorm() );
                        int toEnd = KiROUND( ( *meet - other->GetEnd() ).EuclideanNorm() );

                        if( std::min( toStart, toEnd ) <= other->GetWidth() / 2 )
                            continue;   // at its end: a corner, not a T

                        arms.push_back( { other, unit( VECTOR2D( other->GetStart() - *meet ) ), toStart } );
                        arms.push_back( { other, unit( VECTOR2D( other->GetEnd() - *meet ) ), toEnd } );
                        junction = *meet;
                        through = true;
                        break;
                    }
                }

                if( arms.size() < 2 )
                    continue;   // an end, a bend or a width change, not a T

                // The crossing track: the two arms that run on most nearly in line
                size_t bestA = 0, bestB = 0;
                double bestCos = 1.0;

                for( size_t ii = 0; ii < arms.size(); ++ii )
                {
                    for( size_t jj = ii + 1; jj < arms.size(); ++jj )
                    {
                        double cosAB = arms[ii].dir.Dot( arms[jj].dir );

                        if( cosAB < bestCos )
                        {
                            bestCos = cosAB;
                            bestA = ii;
                            bestB = jj;
                        }
                    }
                }

                if( bestCos > IN_LINE_COS )
                    continue;   // a Y or a star: no crossing track to fillet against

                const VECTOR2D stemDir = unit( VECTOR2D( farEnd - junction ) );

                // The stem itself must not be one of the in-line pair (it is not, as it is not
                // an arm), and must not run in line with either of them.
                if( std::abs( cross( stemDir, arms[bestA].dir ) ) < MIN_SIN_ANGLE
                        || std::abs( cross( stemDir, arms[bestB].dir ) ) < MIN_SIN_ANGLE )
                {
                    continue;
                }

                // Rebuilt only when the stem or a crossing track changed; otherwise the fillets
                // already there were not removed as stale, and building again would duplicate
                // them.
                if( !changed( stem ) && !changed( arms[bestA].track ) && !changed( arms[bestB].track ) )
                    continue;

                for( size_t side : { bestA, bestB } )
                {
                    const ARM& arm = arms[side];
                    int        crossWidth = arm.track->GetWidth();

                    // A stem wider than the limit (a ratio of the crossing width) gets none
                    if( stem->GetWidth() > crossWidth * std::max( params.m_WidthtoSizeFilterRatio, 0.1 ) )
                        continue;

                    TJUNCTION_CORNER corner;
                    corner.junction = junction;
                    corner.stemDir = stemDir;
                    corner.crossDir = arm.dir;
                    corner.stemHalfWidth = stem->GetWidth() / 2;
                    corner.crossHalfWidth = crossWidth / 2;
                    corner.stemReach = KiROUND( ( farEnd - junction ).EuclideanNorm() );
                    corner.crossReach = arm.reach;

                    // Slots 2 and 3, so a fillet never takes the UUID of a track-to-track teardrop
                    // of the same pair (slot 0).  A track running through is one track, so its two
                    // sides need a slot each.
                    int  slot = through ? ( side == bestA ? 2 : 3 ) : 2;
                    KIID uuid = teardropUuid( stem, arm.track, slot );

                    const std::vector<const BOARD_ITEM*> exempt = { stem, arms[bestA].track,
                                                                    arms[bestB].track };

                    std::vector<VECTOR2I> points;
                    std::vector<VECTOR2I> fitted;

                    auto fits =
                            [&]( double aScale ) -> bool
                            {
                                return ComputeTJunctionFillet( params, corner, aScale, maxError, points )
                                       && !collidesWithOtherNets( points, stem, exempt );
                            };

                    if( fits( 1.0 ) )
                    {
                        fitted = points;
                    }
                    else if( fits( MIN_FILLET_SCALE ) )
                    {
                        // Bisect to the largest that fits: the asked-for size knows nothing of
                        // the copper, keepouts and board edge nearby.
                        double lo = MIN_FILLET_SCALE, hi = 1.0;
                        fitted = points;

                        for( int ii = 0; ii < 5; ++ii )
                        {
                            double mid = ( lo + hi ) / 2;

                            if( fits( mid ) )
                            {
                                lo = mid;
                                fitted = points;
                            }
                            else
                            {
                                hi = mid;
                            }
                        }
                    }

                    if( fitted.size() >= 3 )
                        createAndAddTeardropWithMask( aCommit, TD_TYPE_TRACKEND, fitted, stem, uuid );
                }
            }
        }
    }

    if( aSetPriorities )
        setTeardropPriorities();
}
