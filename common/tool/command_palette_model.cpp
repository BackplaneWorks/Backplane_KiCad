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
 * You should have received a copy of the GNU General Public License along
 * with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <tool/command_palette_model.h>

#include <algorithm>
#include <climits>

#include <wx/tokenzr.h>
#include <wx/crt.h>
#include <wx/unichar.h>

namespace
{
// Scoring weights.  Only their order matters: a fit that begins the label beats one that begins
// a later word, which beats one in the middle of a word; unbroken runs beat scattered letters.
const int SCORE_MATCH = 16;        // every matched character
const int BONUS_FIRST_CHAR = 48;   // matched at the very start of the candidate
const int BONUS_WORD_START = 32;   // matched at the start of a word
const int BONUS_CONSECUTIVE = 36;  // matched right after the previous match
const int BONUS_PREFIX = 16;       // per character, when the label begins with the query
const int BONUS_INITIAL = 14;      // per character, when the query is the label's initials
const int PENALTY_GAP = 6;         // each break between matched characters
const int PENALTY_LEADING_MAX = 9; // per skipped character before the first match, capped

// Fields other than the label count for less.
const int LABEL_WEIGHT = 4;
const int CATEGORY_WEIGHT = 2;
const int DETAIL_WEIGHT = 1;
const int HOTKEY_WEIGHT = 3;

const int RECENT_BONUS_MAX = 40;   // the latest command; fades with age


bool isSeparator( wxUniChar aCh )
{
    return aCh == ' ' || aCh == '-' || aCh == '_' || aCh == '/' || aCh == '.' || aCh == '('
           || aCh == ':' || aCh == '+';
}


bool isWordStart( const wxString& aText, size_t aIdx )
{
    if( aIdx == 0 )
        return true;

    wxUniChar prev = aText[aIdx - 1];
    wxUniChar cur = aText[aIdx];

    if( isSeparator( prev ) )
        return true;

    // camelCase and digit boundaries
    return ( wxIsupper( cur ) && wxIslower( prev ) ) || ( wxIsdigit( cur ) && !wxIsdigit( prev ) );
}
} // namespace


int COMMAND_PALETTE_MODEL::FuzzyScore( const wxString& aQuery, const wxString& aCandidate,
                                       std::vector<int>* aPositions )
{
    if( aPositions )
        aPositions->clear();

    const size_t n = aQuery.length();
    const size_t m = aCandidate.length();

    if( n == 0 || n > m )
        return 0;

    const wxString query = aQuery.Lower();
    const wxString cand = aCandidate.Lower();

    // Lower() can change the length for a few scripts; then the word boundaries of the
    // original no longer line up, so read them from the lowered text.
    const wxString& shape = cand.length() == m ? aCandidate : cand;
    const size_t    len = cand.length();

    if( n > len )
        return 0;

    // Best alignment by dynamic programming over (query char, candidate char):
    //   M[i][j]  best score with query[i] matched exactly at candidate[j]
    //   B[i][j]  best M[i][k] over k <= j, and bestAt[i][j] the k that gives it
    const int NONE = INT_MIN / 2;

    std::vector<int>  M( n * len, NONE );
    std::vector<int>  B( n * len, NONE );
    std::vector<int>  bestAt( n * len, -1 );
    std::vector<char> fromConsecutive( n * len, 0 );

    auto at = [len]( size_t i, size_t j )
              {
                  return i * len + j;
              };

    for( size_t i = 0; i < n; ++i )
    {
        for( size_t j = i; j < len; ++j )
        {
            if( query[i] == cand[j] )
            {
                int bonus = SCORE_MATCH;

                if( j == 0 )
                    bonus += BONUS_FIRST_CHAR;
                else if( isWordStart( shape, j ) )
                    bonus += BONUS_WORD_START;

                if( i == 0 )
                {
                    M[at( i, j )] = bonus - std::min<int>( (int) j, PENALTY_LEADING_MAX );
                }
                else
                {
                    int consecutive = M[at( i - 1, j - 1 )];
                    int afterGap = j >= 2 && j - 2 >= i - 1 ? B[at( i - 1, j - 2 )] : NONE;

                    if( consecutive > NONE )
                        consecutive += BONUS_CONSECUTIVE;

                    if( afterGap > NONE )
                        afterGap -= PENALTY_GAP;

                    if( consecutive > NONE && consecutive >= afterGap )
                    {
                        M[at( i, j )] = consecutive + bonus;
                        fromConsecutive[at( i, j )] = 1;
                    }
                    else if( afterGap > NONE )
                    {
                        M[at( i, j )] = afterGap + bonus;
                    }
                }
            }

            B[at( i, j )] = M[at( i, j )];
            bestAt[at( i, j )] = M[at( i, j )] > NONE ? (int) j : -1;

            // On a tie keep the earlier match: it reads more naturally when emphasised
            if( j > i && B[at( i, j - 1 )] >= B[at( i, j )] )
            {
                B[at( i, j )] = B[at( i, j - 1 )];
                bestAt[at( i, j )] = bestAt[at( i, j - 1 )];
            }
        }
    }

    int best = B[at( n - 1, len - 1 )];

    if( best <= NONE )
        return 0;

    if( aPositions )
    {
        aPositions->resize( n );

        size_t j = (size_t) bestAt[at( n - 1, len - 1 )];

        for( size_t i = n; i-- > 0; )
        {
            ( *aPositions )[i] = (int) j;

            if( i == 0 )
                break;

            if( fromConsecutive[at( i, j )] )
                --j;
            else
                j = (size_t) bestAt[at( i - 1, j - 2 )];
        }
    }

    // Initials typed from the first word on ("rst" for Route Single Track) are a deliberate
    // abbreviation: they outrank a fit that merely strings better runs together elsewhere
    // ("Ratsnest Mode (3-state)").
    // ...but not a label that simply begins with what was typed ("zone" for Zones).
    if( cand.StartsWith( query ) )
    {
        best += (int) n * BONUS_PREFIX;
    }
    else if( n >= 2 && query[0] == cand[0] )
    {
        std::vector<int> initials = { 0 };

        for( size_t j = 1; j < len && initials.size() < n; ++j )
        {
            if( isWordStart( shape, j ) && cand[j] == query[initials.size()] )
                initials.push_back( (int) j );
        }

        if( initials.size() == n )
        {
            best += (int) n * BONUS_INITIAL;

            if( aPositions )
                *aPositions = std::move( initials );
        }
    }

    // A fit is always worth something, however scattered.
    return std::max( best, 1 );
}


void COMMAND_PALETTE_MODEL::SetEntries( std::vector<COMMAND_PALETTE_ENTRY> aEntries )
{
    m_entries = std::move( aEntries );
}


void COMMAND_PALETTE_MODEL::SetRecent( std::vector<std::string> aRecent )
{
    m_recent = std::move( aRecent );

    if( m_recent.size() > MAX_RECENT )
        m_recent.resize( MAX_RECENT );
}


void COMMAND_PALETTE_MODEL::NoteUsed( const std::string& aId )
{
    if( aId.empty() )
        return;

    m_recent.erase( std::remove( m_recent.begin(), m_recent.end(), aId ), m_recent.end() );
    m_recent.insert( m_recent.begin(), aId );

    if( m_recent.size() > MAX_RECENT )
        m_recent.resize( MAX_RECENT );
}


int COMMAND_PALETTE_MODEL::recentRank( const std::string& aId ) const
{
    auto it = std::find( m_recent.begin(), m_recent.end(), aId );

    return it == m_recent.end() ? -1 : (int) std::distance( m_recent.begin(), it );
}


wchar_t COMMAND_PALETTE_MODEL::QueryScope( const wxString& aQuery, wxString* aRest ) const
{
    wxString query = aQuery;
    query.Trim( false );

    if( aRest )
        *aRest = query;

    if( query.empty() )
        return 0;

    const wchar_t first = query[0];

    for( const COMMAND_PALETTE_ENTRY& entry : m_entries )
    {
        if( entry.scope != 0 && entry.scope == first )
        {
            if( aRest )
                *aRest = query.Mid( 1 );

            return first;
        }
    }

    return 0;
}


std::vector<COMMAND_PALETTE_MATCH> COMMAND_PALETTE_MODEL::Filter( const wxString& aQuery ) const
{
    std::vector<COMMAND_PALETTE_MATCH> result;
    result.reserve( m_entries.size() );

    wxString      rest;
    const wchar_t scope = QueryScope( aQuery, &rest );
    wxArrayString words = wxStringTokenize( rest, wxS( " \t" ), wxTOKEN_STRTOK );

    // What decides between two rows of the same score
    auto tieBreak = [this]( const COMMAND_PALETTE_MATCH& a, const COMMAND_PALETTE_MATCH& b )
                    {
                        const COMMAND_PALETTE_ENTRY& ea = m_entries[a.entry];
                        const COMMAND_PALETTE_ENTRY& eb = m_entries[b.entry];

                        if( ea.enabled != eb.enabled )
                            return ea.enabled;

                        if( ea.label.length() != eb.label.length() )
                            return ea.label.length() < eb.label.length();

                        int cmp = ea.label.CmpNoCase( eb.label );

                        if( cmp != 0 )
                            return cmp < 0;

                        return a.entry < b.entry;
                    };

    if( words.empty() )
    {
        for( int i = 0; i < (int) m_entries.size(); ++i )
        {
            if( m_entries[i].scope != scope )
                continue;

            COMMAND_PALETTE_MATCH match;
            match.entry = i;

            int rank = recentRank( m_entries[i].id );

            // Recent ones first in their order, then all the others
            match.score = rank >= 0 ? (int) MAX_RECENT - rank : 0;
            result.push_back( std::move( match ) );
        }

        std::stable_sort( result.begin(), result.end(),
                          [this]( const COMMAND_PALETTE_MATCH& a, const COMMAND_PALETTE_MATCH& b )
                          {
                              if( a.score != b.score )
                                  return a.score > b.score;

                              int cmp = m_entries[a.entry].label.CmpNoCase( m_entries[b.entry].label );

                              if( cmp != 0 )
                                  return cmp < 0;

                              return a.entry < b.entry;
                          } );

        return result;
    }

    std::vector<int> positions;

    for( int i = 0; i < (int) m_entries.size(); ++i )
    {
        const COMMAND_PALETTE_ENTRY& entry = m_entries[i];

        if( entry.scope != scope )
            continue;

        COMMAND_PALETTE_MATCH        match;
        bool                         all = true;

        match.entry = i;

        for( const wxString& word : words )
        {
            int labelScore = FuzzyScore( word, entry.label, &positions ) * LABEL_WEIGHT;
            int best = labelScore;
            bool inLabel = labelScore > 0;

            int other = FuzzyScore( word, entry.category ) * CATEGORY_WEIGHT;

            // The description is prose: a scattered subsequence there means nothing, so only
            // a whole-word-start run counts.
            if( !entry.detail.empty() && word.length() >= 3 )
            {
                wxString detail = entry.detail.Lower();
                wxString lowered = word.Lower();
                size_t   found = detail.find( lowered );

                while( found != wxString::npos )
                {
                    if( isWordStart( detail, found ) )
                    {
                        other = std::max( other, (int) word.length() * SCORE_MATCH * DETAIL_WEIGHT );
                        break;
                    }

                    found = detail.find( lowered, found + 1 );
                }
            }

            if( !entry.hotkey.empty() && entry.hotkey.CmpNoCase( word ) == 0 )
                other = std::max( other, (int) word.length() * SCORE_MATCH * HOTKEY_WEIGHT );

            if( other > best )
            {
                best = other;
                inLabel = false;
            }

            if( best <= 0 )
            {
                all = false;
                break;
            }

            match.score += best;

            if( inLabel )
                match.positions.insert( match.positions.end(), positions.begin(), positions.end() );
        }

        if( !all )
            continue;

        int rank = recentRank( entry.id );

        if( rank >= 0 )
            match.score += std::max( RECENT_BONUS_MAX - 2 * rank, 4 );

        std::sort( match.positions.begin(), match.positions.end() );
        match.positions.erase( std::unique( match.positions.begin(), match.positions.end() ),
                               match.positions.end() );

        result.push_back( std::move( match ) );
    }

    std::stable_sort( result.begin(), result.end(),
                      [&tieBreak]( const COMMAND_PALETTE_MATCH& a, const COMMAND_PALETTE_MATCH& b )
                      {
                          if( a.score != b.score )
                              return a.score > b.score;

                          return tieBreak( a, b );
                      } );

    return result;
}
