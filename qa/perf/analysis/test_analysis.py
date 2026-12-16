# SPDX-License-Identifier: GPL-3.0-or-later
import json
from pathlib import Path
import unittest
from unittest.mock import patch

import audit
import compare
import report


class TestEvidence(unittest.TestCase):
    def test_statistics(self):
        raw = [dict(wall_ns=w*1000000, cpu_ns=c*1000000) for w, c in [(10, 32), (60, 16), (12, 2)]]
        self.assertEqual(report.timing(raw), dict(n=3, wall_ms=12, p95_ms=60, cpu_ms=16, cpu_p95_ms=32))

    def test_route_gate(self):
        def sample(event, trial, count):
            return [((trial,), [("1", "1", event, "10", "20")])] * count

        def outcomes(hits):
            trial = dict(moves=1, successful=1, at_cursor=hits, targets=0,
                         start_failures=0, assertions=0)
            return {"board": {"shove": {"trials": [trial] * 6, "variable_moves": []}}}

        def check(before, after, old=1, new=1):
            with patch.object(compare, "trace_records", side_effect=[before, after]):
                return compare.compare_routes(Path("base"), Path("run"), ("board", "shove"),
                                              outcomes(old), outcomes(new))

        original = sample("1", "A", 6)
        self.assertTrue(check(original, original)["outcome_gate"])
        changed = sample("0", "A", 1) + original[1:]
        result = check(original, changed)
        self.assertFalse(result["outcome_gate"])
        self.assertEqual(result["cursor_losses"], "1")
        self.assertEqual(result["new_trace_moves"], "1")
        self.assertFalse(check(original, original, new=0)["outcome_gate"])
        with self.assertRaises(ValueError):
            check(original, sample("1", "B", 6))

    def test_violation_multiset(self):
        def run(items, date):
            doc = {"date": date, "violations": items, "unconnected_items": [], "schematic_parity": []}
            return audit.canonical(Path("drc.json"), "drc_cli", json.dumps(doc).encode())

        a = {"type": "a", "items": [{"pos": [3, 4]}]}
        b = {"type": "b", "items": [{"pos": [3, 4]}]}
        self.assertEqual(run([a, b], "1"), run([b, a], "2"))
        self.assertNotEqual(run([a, b], "1"), run([b, a, a], "1"))
        self.assertNotEqual(run([a], "1"), run([dict(a, items=[{"pos": [3, 5]}])], "1"))

    def test_plot_coordinates(self):
        data = b"%TF.CreationDate,2026-01-01T00:01:59+00:00*%\nX100Y234D01*\n"
        check = lambda d: audit.canonical(Path("copper.gtl"), "gerbers", d)
        self.assertEqual(check(data), check(data.replace(b"59+", b"33+")))
        self.assertNotEqual(check(data), check(data.replace(b"234", b"235")))

    def test_presentation_relabel(self):
        pre = b"DATA;\n#1 = CARTESIAN_POINT('',(1.,2.,3.));\n"
        tag = b"MECHANICAL_DESIGN_GEOMETRIC_PRESENTATION_REPRESENTATION"
        end = b"ENDSEC;\nEND-ISO-10303-21;\n"
        a = pre + b"#2 = " + tag + b"('',(#3,#4),#1);\n#3 = A('a b',#1);\n#4 = B(#1);\n" + end
        b = pre + b"#2 = " + tag + b"('',(#4,#3),#1);\n#3 = B(#1);\n#4 = A('a b',#1);\n" + end
        self.assertEqual(audit.step(a), audit.step(b))
        for old, new in [(b"1.", b"1.001"), (b"a b", b"ab"), (b"#4,#3", b"#3,#4"),
                         (b"#4,#3", b"#3,#3"), (b"B(#1)", b"B(#4)")]:
            self.assertNotEqual(audit.step(a), audit.step(b.replace(old, new)))
        with self.assertRaises(ValueError):
            audit.step(b.replace(b"#4,#3", b"#9,#3"))


if __name__ == "__main__":
    unittest.main()
