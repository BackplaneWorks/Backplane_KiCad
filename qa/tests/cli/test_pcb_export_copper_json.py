#
# This program source code file is part of KiCad, a free EDA CAD application.
#
# Copyright The KiCad Developers, see AUTHORS.txt for contributors.
#
#  This program is free software; you can redistribute it and/or modify
#  it under the terms of the GNU General Public License as published by
#  the Free Software Foundation; either version 2 of the License, or
#  (at your option) any later version.
#
#  This program is distributed in the hope that it will be useful,
#  but WITHOUT ANY WARRANTY; without even the implied warranty of
#  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
#  GNU General Public License for more details.
#
#  You should have received a copy of the GNU General Public License
#  along with this program.  If not, see <https://www.gnu.org/licenses/>.
#

import json
from pathlib import Path
import utils
from conftest import KiTestFixture


def test_pcb_export_copper_json_basic_and_filters(kitest: KiTestFixture, tmp_path: Path):
    board = kitest.get_data_file_path("cli/basic_test/basic_test.kicad_pcb")
    out_all = tmp_path / "copper_all.json"

    stdout, stderr, rc = utils.run_and_capture([
        utils.kicad_cli(),
        "pcb",
        "export",
        "copper-json",
        "-o",
        str(out_all),
        str(board),
    ])
    assert rc == 0, f"copper-json failed: stdout={stdout}\nstderr={stderr}"
    assert out_all.exists()

    doc = json.loads(out_all.read_text(encoding="utf-8"))
    assert doc["schema_version"] == 1
    assert doc["units"] == "mm"
    assert doc["coord_system"] == "kicad_pcb"
    assert doc["board_thickness_mm"] > 0.0
    assert len(doc["stackup"]) >= 3

    # Verify stackup Z-heights are contiguous from board_thickness_mm down to 0.0.
    z_cursor = doc["board_thickness_mm"]
    for item in doc["stackup"]:
        assert abs(item["z_top_mm"] - z_cursor) < 1e-4
        assert abs((item["z_top_mm"] - item["z_bottom_mm"]) - item["thickness_mm"]) < 1e-4
        z_cursor = item["z_bottom_mm"]
    assert abs(z_cursor) < 1e-4

    assert len(doc["layers"]) >= 2
    first_net = None
    for layer in doc["layers"]:
        for net_entry in layer["nets"]:
            if net_entry["net"]:
                first_net = net_entry["net"]
                break
        if first_net:
            break

    # Layer filter test: F.Cu only.
    out_fcu = tmp_path / "copper_fcu.json"
    stdout, stderr, rc = utils.run_and_capture([
        utils.kicad_cli(),
        "pcb",
        "export",
        "copper-json",
        "--layers",
        "F.Cu",
        "-o",
        str(out_fcu),
        str(board),
    ])
    assert rc == 0, f"copper-json --layers F.Cu failed: {stderr}"
    doc_fcu = json.loads(out_fcu.read_text(encoding="utf-8"))
    assert [l["canonical_name"] for l in doc_fcu["layers"]] == ["F.Cu"]

    # Net filter test (if the board has at least one named net with copper).
    if first_net:
        out_net = tmp_path / "copper_net.json"
        stdout, stderr, rc = utils.run_and_capture([
            utils.kicad_cli(),
            "pcb",
            "export",
            "copper-json",
            "--nets",
            first_net,
            "-o",
            str(out_net),
            str(board),
        ])
        assert rc == 0, f"copper-json --nets failed: {stderr}"
        doc_net = json.loads(out_net.read_text(encoding="utf-8"))
        for layer in doc_net["layers"]:
            for net_entry in layer["nets"]:
                assert net_entry["net"] == first_net


def test_pcb_export_copper_json_rejects_non_copper_layer(kitest: KiTestFixture, tmp_path: Path):
    board = kitest.get_data_file_path("cli/basic_test/basic_test.kicad_pcb")
    out_bad = tmp_path / "copper_bad.json"

    stdout, stderr, rc = utils.run_and_capture([
        utils.kicad_cli(),
        "pcb",
        "export",
        "copper-json",
        "--layers",
        "Edge.Cuts",
        "-o",
        str(out_bad),
        str(board),
    ])
    assert rc != 0
    assert not out_bad.exists()
