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

#ifndef COMMAND_PALETTE_MODEL_H
#define COMMAND_PALETTE_MODEL_H

#include <string>
#include <vector>

#include <wx/string.h>

/**
 * One command the palette can run.
 */
struct COMMAND_PALETTE_ENTRY
{
    std::string id;          ///< Stable identifier (the TOOL_ACTION name)
    wxString    label;       ///< What the person reads and searches ("Route Single Track")
    wxString    detail;      ///< Longer description; searched with a lower weight
    wxString    category;    ///< Where it belongs ("Router", "Edit"); searched with a lower weight
    wxString    hotkey;      ///< The key that runs it, already formatted, or empty
    int         icon = -1;   ///< BITMAPS value, or -1
    bool        enabled = true;
    bool        checked = false;

    /**
     * Zero for a command.  Otherwise the character that brings this kind of entry up when the
     * query begins with it ('@' for a footprint, '#' for a net, ':' for a layer): such entries
     * are places to go to, far too many to mix with the commands.
     */
    wchar_t     scope = 0;
};


/**
 * One row of a palette result.
 */
struct COMMAND_PALETTE_MATCH
{
    int              entry = -1;   ///< Index into the model's entries
    int              score = 0;    ///< Higher is better
    std::vector<int> positions;    ///< Characters of the label that matched (for emphasis)
};


/**
 * The searchable list behind the command palette: holds the commands, ranks them against what
 * was typed, and remembers which were run recently.  No GUI, so it can be tested on its own.
 */
class COMMAND_PALETTE_MODEL
{
public:
    /**
     * Score how well a query fits a candidate.  The query's characters must occur in the
     * candidate in order (case does not matter); a fit scores higher when it begins the
     * candidate, begins its words, and runs unbroken.
     *
     * @param aPositions receives the indices of the matched characters, when not null.
     * @return a score above zero for a fit, zero for none.  An empty query fits nothing.
     */
    static int FuzzyScore( const wxString& aQuery, const wxString& aCandidate,
                           std::vector<int>* aPositions = nullptr );

    void SetEntries( std::vector<COMMAND_PALETTE_ENTRY> aEntries );

    const std::vector<COMMAND_PALETTE_ENTRY>& Entries() const { return m_entries; }

    /**
     * Rank the entries against a query of one or more words.  Every word has to fit the entry
     * somewhere (label, category, detail or hotkey).  With an empty query all entries come
     * back: the recently used first, the rest by label.
     *
     * Only the commands are ranked, unless the query begins with the scope character of some
     * entries: then only those are, against the rest of the query.
     *
     * Among equal fits a recently used command comes first, then an enabled one before a
     * disabled one, then the shorter label.
     */
    std::vector<COMMAND_PALETTE_MATCH> Filter( const wxString& aQuery ) const;

    /**
     * The scope a query asks for: its first character when some entry has that scope, else
     * zero.  @a aRest receives the query without the scope character.
     */
    wchar_t QueryScope( const wxString& aQuery, wxString* aRest = nullptr ) const;

    /**
     * Record that a command was run, so it ranks first next time.
     */
    void NoteUsed( const std::string& aId );

    /**
     * The commands run so far, the latest first.
     */
    const std::vector<std::string>& Recent() const { return m_recent; }

    void SetRecent( std::vector<std::string> aRecent );

    /// The most commands remembered as recently used.
    static constexpr size_t MAX_RECENT = 24;

private:
    /// Place in the recent list: 0 for the latest, -1 when never run.
    int recentRank( const std::string& aId ) const;

    std::vector<COMMAND_PALETTE_ENTRY> m_entries;
    std::vector<std::string>           m_recent;
};

#endif // COMMAND_PALETTE_MODEL_H
