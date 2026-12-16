#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Replay fast decisions through the full predicates in an untimed QA executable."""
import argparse
from pathlib import Path

from router_evidence import rows, write


def full_lines(name, source):
    if name == "pns_router.cpp":
        marker = "kperf::Timer timerScope( kperf::MOVE );"
        assert source.count(marker) == 1
        source = source.replace(marker, marker + " kperf::LineMove lineMove;")
    elif name == "pns_kicad_iface.cpp":
        replacements = (
            ("const bool classified = !aNeedName", "const bool classified = !kperf::fresh && !aNeedName"),
            ("    const bool bothOwned =", """    kperf::fresh = false;
    std::optional<int> cachedLine;
    auto observe = [&]( int value )
    {
        auto [it, fresh] = oldLines.try_emplace(
                TEMP_CLEARANCE_CACHE_KEY( aA, aB, aUseClearanceEpsilon, true ), value );
        kperf::lineConflicts += !fresh && it->second != value;
    };""", True),
            ("            slot = int( line )", """            if( count )
            {
                kperf::fresh = kperf::queries++ % kperf::parts == kperf::part;
                kperf::lineChecks += kperf::fresh;
            }""", True),
            ("                    return hit->clearance;", """                {
                    if( !kperf::fresh )
                    {
                        if( count )
                            observe( hit->clearance );
                        return hit->clearance;
                    }

                    cachedLine = hit->clearance;
                }"""),
            ("    std::unordered_map<HULL_CACHE_KEY, SHAPE_LINE_CHAIN> m_hullCache;",
             "    decltype( m_tempClearanceCache ) oldLines;", True),
            ("    // Remember this result so we don't recompute it.", """
    if( track.classes )
        observe( rv );

    if( cachedLine )
    {
        kperf::mismatches += *cachedLine != rv;
        return rv;
    }
""", True))
        for old, new, *prepend in replacements:
            assert source.count(old) == 1
            source = source.replace(old, new + "\n" + old if prepend else new)
        assert source.count("m_tempClearanceCache.clear();") == 2
        source = source.replace("m_tempClearanceCache.clear();", "m_tempClearanceCache.clear(); oldLines.clear();")
    return r"""
#include <cstdlib>
namespace kperf
{
inline thread_local unsigned long lineChecks, lineConflicts, queries, mismatches;
inline thread_local bool fresh;
inline thread_local unsigned part = 0, parts = 1;
struct LineMove
{
    LineMove()
    {
        lineChecks = lineConflicts = queries = mismatches = 0;
        if( auto p = std::getenv( "KPERF_LINE_PART" ) )
            sscanf( p, "%u/%u", &part, &parts );
        if( !parts || part >= parts )
            abort();
    }
    ~LineMove()
    {
        fprintf( stderr, "KPERF_PART %u %lu %lu %lu %lu\n", serial + 1, queries, lineChecks,
                 lineConflicts, mismatches );
        fprintf( stderr, "KPERF_LINES %u %lu %lu\n", serial + 1, lineChecks, lineConflicts );
    }
};
}
""" + source


def instrument(name, source):
    def change(old, new):
        nonlocal source
        if source.count(old) != 1:
            raise RuntimeError(f"expected one {old!r} in {name}")
        source = source.replace(old, new)

    if name == "pns_router.cpp":
        entry = "kperf::Timer timerScope( kperf::MOVE );"
        change(entry, entry + " kperf::CheckMove checked;")
    elif name == "pns_kicad_iface.cpp":
        start = "const bool bothOwned ="
        change(start, "std::optional<int> cached;\n    " + start)
        # Keep the exact accelerated evaluation, then repeat with every segment.
        start = "                DRC_GEOMETRY_INVARIANT_CONDITIONS invariantConditions;"
        loop = source.index(start)
        end = source.index("                return bestConstraint;", loop)
        original = source[loop:end]
        reference = original.replace("const bool classified = !aNeedName",
                                     "const bool classified = false && !aNeedName")
        confirmation = """
                if( classified )
                {
                    DRC_CONSTRAINT result = bestConstraint;
                    bestConstraint = DRC_CONSTRAINT();
""" + reference + """
                    ++kperf::checks[6];
                    kperf::checks[7] += result.IsNull() != bestConstraint.IsNull()
                        || ( !result.IsNull() && ( result.GetParentRule() != bestConstraint.GetParentRule()
                            || result.GetSeverity() != bestConstraint.GetSeverity()
                            || result.m_Value.HasMin() != bestConstraint.m_Value.HasMin()
                            || result.m_Value.Min() != bestConstraint.m_Value.Min() ) );
                }
"""
        source = source[:end] + confirmation + source[end:]
        change("return hit->clearance;", "cached = hit->clearance;")
        end = "    // Remember this result so we don't recompute it."
        change(end, """
    if( cached )
    {
        ++kperf::checks[0];
        kperf::checks[1] += *cached != rv;
        return *cached;
    }
""" + end)
    elif name == "pns_node.cpp":
        test = "if( margin >= 0 && margin < INT_MAX && !b->Seg().Collide( a->Seg(), int( margin ) ) )"
        change(test + "\n                return true;", test + """
            {
                ++kperf::checks[2];
                OBSTACLES reference;
                COLLISION_SEARCH_CONTEXT ctx( reference, m_ctx->options );
                aCandidate->Collide( m_item, m_node, m_layerContext.value_or( -1 ), &ctx );
                kperf::checks[3] += !reference.empty();
                return true;
            }""")
        check = "        for( const auto& [item, clearance] : it->second )"
        change(check, """
        if( !inserted )
        {
            ++kperf::checks[4];
            OBSTACLES reference;
            QueryColliding( &s, reference, aOpts );
            std::vector<std::pair<ITEM*, int>> contacts;
            for( const OBSTACLE& obs : reference )
                contacts.emplace_back( obs.m_item, obs.m_clearance );
            kperf::checks[5] += contacts != it->second;
        }
""" + check)
    return r"""
namespace kperf
{
inline thread_local unsigned long checks[8];
struct CheckMove
{
    CheckMove() { for( auto& count : checks ) count = 0; }
    ~CheckMove()
    {
        fprintf( stderr, "KPERF_CHECK %u", serial + 1 );
        for( auto count : checks ) fprintf( stderr, " %lu", count );
        fprintf( stderr, "\n" );
    }
};
}
""" + source


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("directory", type=Path)
    ap.add_argument("dest", type=Path)
    args = ap.parse_args()
    results = []
    failures = []
    for board in ("jetson", "hubble", "miner"):
        for mode in ("shove", "walkaround"):
            path = args.directory / board / mode / "timer/stderr"
            probes = rows(path, "KPERF_CHECK")
            count = 400 if board == "jetson" else 432
            if [p[0] for p in probes] != list(range(1, count+1)):
                raise ValueError(f"incomplete replay at {path}")
            keys = ["clearance", "clearance_errors", "bounds", "bounds_errors", "contacts", "contacts_errors",
                    "line_classes", "line_class_errors"]
            totals = dict(zip(keys, map(sum, zip(*(p[1:] for p in probes), strict=True)), strict=True))
            results.append(dict(board=board, mode=mode, moves=count, **totals))
            for serial, *checks in probes:
                if any(checks[1::2]):
                    failures.append((board, mode, serial, checks))
    write(args.dest / "router-checks.csv", results)
    if failures or any(not sum(r[k] for r in results) for k in keys[::2]):
        raise SystemExit(f"router check failed {failures[:10]}")


if __name__ == "__main__":
    main()
