#
# This program source code file is part of KiCad, a free EDA CAD application.
#
# Copyright The KiCad Developers, see AUTHORS.txt for contributors.
#
# This program is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 2 of the License, or
# (at your option) any later version.
#
# This program is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
# GNU General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this program.  If not, see <https://www.gnu.org/licenses/>.
#

import json
from pathlib import Path

import pytest

import utils


@pytest.mark.parametrize("refs,missing", [("J7", []), ("J7,D4", ["D4"]), ("UNKNOWN", ["UNKNOWN"])])
def test_pcb_export_step_model_report_and_require_refs(tmp_path: Path, monkeypatch, refs, missing):
    # StickHub uses a local STEP for J7 and an external model for D4. Isolate the
    # external library so the result is independent of the installed model set.
    board = Path(__file__).resolve().parents[3] / "demos" / "stickhub" / "StickHub.kicad_pcb"
    monkeypatch.setenv("KISYS3DMOD", str(tmp_path))
    out_step = tmp_path / "out.step"
    report_path = tmp_path / "model_report.json"
    stdout, stderr, code = utils.run_and_capture([
        utils.kicad_cli(), "pcb", "export", "step", "-f", "-o", out_step,
        "--model-report", report_path, "--require-refs", refs, board,
    ])
    assert (code == 0) == (not missing), stdout + stderr
    assert out_step.stat().st_size > 0
    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert report["schema_version"] == 1
    assert report["required_refs"] == refs.split(",")
    assert report["missing_required_refs"] == missing
    assert report["summary"]["included"] > 0
    assert report["summary"]["unresolved_path"] > 0
    models = {(m["ref"], m["model_index"]): m for m in report["models"]}
    assert models["J7", 1]["status"] == "included"
    assert models["D4", 0]["status"] == "unresolved_path"
