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
import re
import uuid

import utils
from conftest import KiTestFixture


def _make_board_with_models(kitest: KiTestFixture, tmp_path: Path) -> Path:
    src = kitest.get_data_file_path("pcbnew/issue16566.kicad_pcb")
    valid_step = kitest.get_data_file_path("pcbnew/step_model_colors/TO-252-2.step")
    board_path = tmp_path / "test_step_report.kicad_pcb"

    # Build a minimal valid board from issue16566 by keeping its outline and substituting
    # known model paths, plus adding a second footprint with a missing model.
    text = src.read_text(encoding="utf-8")

    # Replace any existing model path on the single footprint with valid_step
    fp_start = text.index("(footprint ")
    # Find matching closing paren of the footprint
    depth = 0
    fp_end = fp_start
    for i in range(fp_start, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if depth == 0:
                fp_end = i + 1
                break

    fp_block = text[fp_start:fp_end]
    # Replace reference and model in U1
    u1_block = re.sub(r'\(property "Reference" "[^"]+"', '(property "Reference" "U1"', fp_block, count=1)
    u1_block = re.sub(r'\(model "[^"]+"', f'(model "{valid_step.as_posix()}"', u1_block, count=1)

    # Clone for J1 with a missing model path and fresh UUIDs
    j1_block = re.sub(r'\(property "Reference" "[^"]+"', '(property "Reference" "J1"', fp_block, count=1)
    j1_block = re.sub(
        r'\(model "[^"]+"',
        f'(model "{(tmp_path / "missing_j1.step").as_posix()}"',
        j1_block,
        count=1,
    )
    j1_block = re.sub(
        r'\(uuid "[0-9a-f-]+"\)',
        lambda _: f'(uuid "{uuid.uuid4()}")',
        j1_block,
    )

    new_text = text[:fp_start] + u1_block + "\n" + j1_block + text[fp_end:]
    board_path.write_text(new_text, encoding="utf-8")
    return board_path


def test_pcb_export_step_model_report_and_require_refs(kitest: KiTestFixture, tmp_path: Path):
    board = _make_board_with_models(kitest, tmp_path)
    out_step = tmp_path / "out.step"
    report_path = tmp_path / "model_report.json"

    # 1. Require only U1 (which has a valid STEP model); J1 is missing but not required -> exit 0
    stdout, stderr, exitcode = utils.run_and_capture([
        utils.kicad_cli(),
        "pcb",
        "export",
        "step",
        "-f",
        "-o",
        str(out_step),
        "--model-report",
        str(report_path),
        "--require-refs",
        "U1",
        str(board),
    ])

    assert exitcode == 0, f"Unexpected failure:\nSTDOUT:\n{stdout}\nSTDERR:\n{stderr}"
    assert out_step.exists()
    assert report_path.exists()

    report = json.loads(report_path.read_text(encoding="utf-8"))
    assert report["schema_version"] == 1
    assert report["required_refs"] == ["U1"]
    assert report["missing_required_refs"] == []
    assert report["summary"]["total_footprints"] == 2
    assert report["summary"]["included"] == 1
    assert report["summary"]["unresolved_path"] == 1

    by_ref = {entry["ref"]: entry for entry in report["models"]}
    assert by_ref["U1"]["status"] == "included"
    assert by_ref["U1"]["model_index"] == 0
    assert by_ref["J1"]["status"] == "unresolved_path"
    assert by_ref["J1"]["model_index"] == 0

    # 2. Require U1,J1 -> must exit non-zero and still write report with missing_required_refs=["J1"]
    fail_report = tmp_path / "model_report_fail.json"
    stdout2, stderr2, exitcode2 = utils.run_and_capture([
        utils.kicad_cli(),
        "pcb",
        "export",
        "step",
        "-f",
        "-o",
        str(out_step),
        "--model-report",
        str(fail_report),
        "--require-refs",
        "U1,J1",
        str(board),
    ])

    assert exitcode2 != 0, f"Expected non-zero exit when required ref J1 is missing"
    assert fail_report.exists()
    report2 = json.loads(fail_report.read_text(encoding="utf-8"))
    assert report2["missing_required_refs"] == ["J1"]
