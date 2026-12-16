# SPDX-License-Identifier: GPL-2.0-or-later
"""Camera framing on a board with its top left corner at (188, 138) mm."""

import pytest
from PIL import Image

import utils


def render(kitest, output, *args):
    board = kitest.get_data_file_path("cli/basic_test/basic_test.kicad_pcb")
    return utils.run_and_capture([
        utils.kicad_cli(), "pcb", "render", "--width", "320", "--height", "320",
        "--background", "transparent", "-o", str(output), *args, str(board)
    ])


@pytest.mark.parametrize("args", [
    ["--focus", "J1,ZZZ999"],
    ["--focus", "J1,,J2"],
    ["--focus", "U1", "--margin-mm", "-1"],
    ["--focus", "U1", "--zoom", "2"],
    ["--focus", "U1", "--focus-bbox", "0,0,1,1"],
    ["--focus-bbox", "1,1,0,0"],
    ["--focus-bbox", "1,1,2,nan"],
    ["--margin-mm", "1"],
])
def test_focus_rejects_bad_input(kitest, tmp_path, args):
    output = tmp_path / "bad.png"
    stdout, stderr, code = render(kitest, output, *args)
    assert code != 0, stdout + stderr
    assert not output.exists()


@pytest.mark.parametrize("args", [
    ["--focus", "U1,J1", "--side", "bottom"],
    ["--focus", "U1", "--rotate", "40,0,45", "--perspective"],
])
def test_focus_refs(kitest, tmp_path, args):
    output = tmp_path / "focus.png"
    stdout, stderr, code = render(kitest, output, "--margin-mm", "1", *args)
    assert code == 0, stdout + stderr
    with Image.open(output) as image:
        assert image.getchannel("A").getpixel((image.width // 2, image.height // 2)) > 0


def test_focus_box_centers_board_corner(kitest, tmp_path):
    output = tmp_path / "corner.png"
    stdout, stderr, code = render(kitest, output, "--focus-bbox", "186,136,190,140")
    assert code == 0, stdout + stderr
    with Image.open(output) as image:
        alpha = image.getchannel("A")
        x, y = image.width // 4, image.height // 4
        assert alpha.getpixel((x, y)) == 0
        assert alpha.getpixel((3 * x, y)) == 0
        assert alpha.getpixel((x, 3 * y)) == 0
        assert alpha.getpixel((3 * x, 3 * y)) > 0
