#!/usr/bin/env python3
"""Generate the rigid-flex fabrication fixture used by QA and the fab-output checks.

Board: two 4-layer rigid islands joined by a 2-layer polyimide flex bridge that
is U-folded by two sequential 90 degree bends, plus a 1-layer ZIF tail with an
FR4 stiffener, coverlay openings over the ZIF fingers, a PSA mounting film and
an EMI shielding film.  The fixture also contains labelled, intentional flex
DRC violations (see DRC_TESTS below).

Run with a KiCad Python that provides the ``pcbnew`` module (stock KiCad 10 is
fine; native artwork uses only upstream tokens, construction data goes to the
``.kicad_pcb.backplane.json`` companion):

    python3 scripts/backplane-create-rigid-flex-fixture.py \
        --output qa/data/pcbnew/backplane_rigid_flex
"""
from pathlib import Path
import argparse
import json
import pcbnew as pcb

FP_LIBS = Path("/usr/share/kicad/footprints")
F_CU, B_CU, IN1_CU, IN2_CU = 0, 2, 4, 6


# The design is drawn in local millimetres and placed at ORIGIN on the sheet so
# the drawing-sheet frame does not cross the board.
ORIGIN = (60.0, 70.0)


def mm(v):
    return pcb.FromMM(v)


def pt(x, y):
    return pcb.VECTOR2I(mm(x + ORIGIN[0]), mm(y + ORIGIN[1]))


def nm(x, y):
    return [round((x + ORIGIN[0]) * 1e6), round((y + ORIGIN[1]) * 1e6)]


def rect(x1, y1, x2, y2, holes=()):
    return {"outline": [nm(x1, y1), nm(x2, y1), nm(x2, y2), nm(x1, y2)],
            "holes": [[nm(*p) for p in h] for h in holes]}


# --- regional sub-stacks ------------------------------------------------------------
# Global Z datum is the centre of the polyimide flex core, which is continuous through
# every region.  Rigid islands laminate FR4 prepreg and outer copper around it.
MAT = {
    "cu18": ("copper", "Copper RA 1/2 oz", 0.018, 0, 0),
    "cu35": ("copper", "Copper ED 1 oz + plating", 0.035, 0, 0),
    "pi": ("dielectric", "Polyimide core Pyralux AP 4.5 mil", 0.114, 3.4, 0.002),
    "fr4": ("prepreg", "FR4 no-flow prepreg Isola 370HR", 0.690, 4.17, 0.016),
}


def stack(sid, name, kind, plies):
    """plies: list of (material key, copper layer or -1) from top to bottom."""
    thicknesses = [MAT[k][2] for k, _ in plies]
    # Locate the flex core so its centre is z=0 in every stack.
    core = next(i for i, (k, _) in enumerate(plies) if k == "pi")
    top = sum(thicknesses[:core]) + thicknesses[core] / 2
    materials, layers, copper = [], [], []
    z = top
    for i, (key, cu) in enumerate(plies):
        cat, name_, t, dk, df = MAT[key]
        mid = f"{sid}-{i}"
        m = {"id": mid, "category": cat, "material": name_, "thickness_nm": round(t * 1e6),
             "min_thickness_nm": round(t * 0.9 * 1e6), "max_thickness_nm": round(t * 1.1 * 1e6)}
        if dk:
            m["dielectric_constant"] = dk
            m["loss_tangent"] = df
        materials.append(m)
        z -= t
        layers.append({"material_id": mid, "global_copper_layer": cu, "z_offset_nm": round(z * 1e6)})
        if cu >= 0:
            copper.append(cu)
    return {"id": sid, "name": name, "kind": kind, "copper_layers": copper,
            "materials": materials, "layers": layers, "continuity_id": "flex-core"}


STACKS = [
    stack("rigid4", "Rigid_4L", "rigid",
          [("cu35", F_CU), ("fr4", -1), ("cu18", IN1_CU), ("pi", -1), ("cu18", IN2_CU),
           ("fr4", -1), ("cu35", B_CU)]),
    stack("flex2", "Flex_2L", "flex", [("cu18", IN1_CU), ("pi", -1), ("cu18", IN2_CU)]),
    stack("flex1", "Flex_1L", "flex", [("cu18", IN1_CU), ("pi", -1)]),
]

OUTLINE = [(0, 0), (30, 0), (30, 10), (60, 10), (60, 0), (90, 0), (90, 11), (125, 11),
           (125, 19), (90, 19), (90, 30), (60, 30), (60, 20), (30, 20), (30, 30), (0, 30)]

REGIONS = [
    {"id": "rigid_a", "name": "Rigid A (fixed)", "stack_id": "rigid4", "shape": rect(0, 0, 30, 30)},
    {"id": "bridge", "name": "Flex bridge", "stack_id": "flex2", "shape": rect(30, 10, 60, 20)},
    {"id": "rigid_b", "name": "Rigid B (folded)", "stack_id": "rigid4", "shape": rect(60, 0, 90, 30)},
    {"id": "tail", "name": "ZIF tail", "stack_id": "flex1", "shape": rect(90, 11, 125, 19)},
]

BENDS = [
    {"id": "B1", "region_id": "bridge", "start": nm(33, 20), "end": nm(33, 10), "angle_degrees": 90,
     "inner_radius_mm": 1.0, "neutral_axis_offset_mm": -1, "moving_side_left": True, "sequence": 1},
    {"id": "B2", "region_id": "bridge", "start": nm(50, 20), "end": nm(50, 10), "angle_degrees": 90,
     "inner_radius_mm": 1.0, "neutral_axis_offset_mm": -1, "moving_side_left": True, "sequence": 2},
]

FINGERS_Y = [14.5, 15.5, 16.5, 17.5]

COVERLAYS = [
    {"id": "CVL-bridge-top", "region_id": "bridge", "coverage": rect(30, 10, 60, 20), "openings": [],
     "material": "Polyimide coverlay Pyralux LF0110 1 mil", "adhesive": "Acrylic", "thickness_nm": 25000,
     "adhesive_thickness_nm": 25000, "top": True, "registration_tolerance_nm": 75000},
    {"id": "CVL-bridge-bot", "region_id": "bridge", "coverage": rect(30, 10, 60, 20), "openings": [],
     "material": "Polyimide coverlay Pyralux LF0110 1 mil", "adhesive": "Acrylic", "thickness_nm": 25000,
     "adhesive_thickness_nm": 25000, "top": False, "registration_tolerance_nm": 75000},
    {"id": "CVL-tail-top", "region_id": "tail", "coverage": rect(90, 11, 125, 19),
     "openings": [rect(118.5, 13.5, 125, 18.5)],
     "material": "Polyimide coverlay Pyralux LF0110 1 mil", "adhesive": "Acrylic", "thickness_nm": 25000,
     "adhesive_thickness_nm": 25000, "top": True, "registration_tolerance_nm": 75000},
    {"id": "CVL-tail-bot", "region_id": "tail", "coverage": rect(90, 11, 125, 19), "openings": [],
     "material": "Polyimide coverlay Pyralux LF0110 1 mil", "adhesive": "Acrylic", "thickness_nm": 25000,
     "adhesive_thickness_nm": 25000, "top": False, "registration_tolerance_nm": 75000},
]

STIFFENERS = [
    # ZIF contact area: 0.15 mm flex core + adhesive + FR4 = 0.30 mm mating thickness.
    {"id": "STF-ZIF", "region_id": "tail", "shape": rect(113, 11, 125, 19), "material": "FR4",
     "adhesive": "3M 467MP", "thickness_nm": 100000, "min_thickness_nm": 90000, "max_thickness_nm": 110000,
     "adhesive_thickness_nm": 50000, "top": False, "role": "ZIF mating thickness 0.30 mm",
     "support_targets": []},
    # DRC TEST 5: polyimide label stiffener placed too close to bend B1.
    {"id": "STF-PI-LABEL", "region_id": "bridge", "shape": rect(35.0, 11, 42, 19),
     "material": "Polyimide (Kapton HN)", "adhesive": "Acrylic", "thickness_nm": 125000,
     "min_thickness_nm": 115000, "max_thickness_nm": 135000, "adhesive_thickness_nm": 25000, "top": True,
     "role": "Marking label", "support_targets": []},
]

FILMS = [
    {"id": "PSA-B", "region_id": "rigid_b", "kind": "psa", "shape": rect(62, 2, 88, 28),
     "material": "3M 467MP", "thickness_nm": 50000, "top": False},
    {"id": "EMI-bridge", "region_id": "bridge", "kind": "emi_shield", "shape": rect(43, 10.5, 48, 19.5),
     "material": "Tatsuta SF-PC5600", "thickness_nm": 18000, "top": True, "ground_net": "GND"},
]

RULES = {"bend_keepout_mm": 0.5, "transition_keepout_mm": 0.75, "min_bend_crossing_angle_deg": 80.0,
         "stiffener_bend_clearance_mm": 0.5, "coverlay_opening_margin_mm": 0.05,
         "check_stacked_copper": True, "require_teardrops": True}

DRC_TESTS = [
    ("1", (52.2, 10.9), "buried via in bend B2 keepout (also no teardrop)"),
    ("2", (50.0, 18.6), "In2 track crosses B2 at 45 deg"),
    ("3", (36.0, 19.0), "stacked In1/In2 tracks across B1 (I-beam)"),
    ("4", (62.0, 19.2), "TP1 pad in rigid-flex transition keepout"),
    ("5", (40.0, 11.6), "PI label stiffener within 0.5 mm of B1"),
]


def load_fp(lib, name):
    fp = pcb.FootprintLoad(str(FP_LIBS / (lib + ".pretty")), name)
    if fp is None:
        raise SystemExit(f"footprint {lib}:{name} not found")
    return fp


def place(board, lib, name, ref, value, x, y, angle=0):
    fp = load_fp(lib, name)
    fp.SetReference(ref)
    fp.SetValue(value)
    fp.SetPosition(pt(x, y))
    fp.SetOrientationDegrees(angle)
    board.Add(fp)
    return fp


def track(board, net, layer, pts, width=0.2):
    for a, b in zip(pts, pts[1:]):
        t = pcb.PCB_TRACK(board)
        t.SetStart(pt(*a))
        t.SetEnd(pt(*b))
        t.SetWidth(mm(width))
        t.SetLayer(layer)
        t.SetNet(net)
        board.Add(t)


def via(board, net, x, y, top=pcb.F_Cu, bottom=pcb.B_Cu):
    v = pcb.PCB_VIA(board)
    v.SetPosition(pt(x, y))
    if top != pcb.F_Cu or bottom != pcb.B_Cu:
        v.SetViaType(pcb.VIATYPE_BURIED if hasattr(pcb, "VIATYPE_BURIED") else pcb.VIATYPE_BLIND_BURIED)
    v.SetLayerPair(top, bottom)
    v.SetWidth(mm(0.6))
    v.SetDrill(mm(0.3))
    v.SetNet(net)
    board.Add(v)
    return v


def make(out: Path):
    pcb.KIID.SeedGenerator(4242)
    board = pcb.BOARD()
    board.SetCopperLayerCount(4)
    ds = board.GetDesignSettings()
    ds.SetBoardThickness(mm(1.6))

    for (ax, ay), (bx, by) in zip(OUTLINE, OUTLINE[1:] + OUTLINE[:1]):
        s = pcb.PCB_SHAPE(board)
        s.SetShape(pcb.SHAPE_T_SEGMENT)
        s.SetStart(pt(ax, ay))
        s.SetEnd(pt(bx, by))
        s.SetLayer(pcb.Edge_Cuts)
        s.SetWidth(mm(0.05))
        board.Add(s)

    nets = {}
    for name in ["GND", "VCC", "SDA", "SCL", "IRQ", "RST", "D0", "D1", "D2", "D3", "IBEAM_A", "IBEAM_B",
                 "BENDVIA", "JOG", "SDA_A", "SCL_A", "TP"]:
        n = pcb.NETINFO_ITEM(board, name)
        board.Add(n)
        nets[name] = n

    # Rigid A: connector + MCU-side buffer
    j1 = place(board, "Connector_PinHeader_2.54mm", "PinHeader_1x04_P2.54mm_Vertical", "J1", "PWR_I2C",
               5, 11.2)
    u1 = place(board, "Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm", "U1", "PCA9306", 18, 15)
    # Rigid B: sensor + decoupling + transition test pad
    u2 = place(board, "Package_SO", "SOIC-8_3.9x4.9mm_P1.27mm", "U2", "TMP117", 74, 15)
    c2 = place(board, "Capacitor_SMD", "C_0603_1608Metric", "C2", "100n", 74, 8.5)
    tp1 = place(board, "TestPoint", "TestPoint_Pad_1.0x1.0mm", "TP1", "TP", 60.9, 19.2)

    for fp, mapping in ((j1, {"1": "VCC", "2": "GND", "3": "SDA_A", "4": "SCL_A"}),
                        (u1, {"4": "GND", "8": "SDA", "7": "SCL", "6": "IRQ", "5": "VCC", "1": "RST", "2": "SDA_A",
                               "3": "SCL_A"}),
                        (u2, {"1": "SDA", "2": "SCL", "3": "IRQ", "4": "VCC", "8": "D0", "7": "D1",
                              "6": "D2", "5": "D3"}),
                        (c2, {"1": "VCC", "2": "GND"}), (tp1, {"1": "TP"})):
        for pad in fp.Pads():
            if pad.GetNumber() in mapping:
                pad.SetNet(nets[mapping[pad.GetNumber()]])

    # Bridge: signals alternate In1/In2 at staggered heights (no I-beam), all crossing the bends
    # perpendicularly.  Each net drops through a via on each rigid island.
    bridge = [("SDA", IN1_CU, 12.0), ("SCL", IN2_CU, 13.5), ("IRQ", IN1_CU, 15.0), ("VCC", IN2_CU, 16.5),
              ("GND", IN1_CU, 18.0)]
    for name, layer, y in bridge:
        via(board, nets[name], 27.5, y)
        via(board, nets[name], 63.0, y)
        track(board, nets[name], layer, [(27.5, y), (63.0, y)], 0.25)

    # F.Cu fan-out from the SOIC pads to the bridge and tail vias (45 degree jogs).
    def fanout(fp, pins, x_turn, via_x, direction):
        for num, via_y in pins:
            pad = next(p for p in fp.Pads() if p.GetNumber() == num)
            px = pcb.ToMM(pad.GetPosition().x) - ORIGIN[0]
            py = pcb.ToMM(pad.GetPosition().y) - ORIGIN[1]
            dy = abs(via_y - py)
            track(board, pad.GetNet(), F_CU,
                  [(px, py), (x_turn, py), (x_turn + direction * dy, via_y), (via_x, via_y)], 0.25)

    # Connector J1 to the translator's A side.
    track(board, nets["SDA_A"], F_CU, [(5, 16.28), (12.0, 16.28), (13.915, 14.365), (15.525, 14.365)], 0.25)
    track(board, nets["SCL_A"], F_CU, [(5, 18.82), (11.0, 18.82), (14.185, 15.635), (15.525, 15.635)], 0.25)

    fanout(u1, [("8", 12.0), ("7", 13.5), ("6", 15.0), ("5", 16.5)], 22.5, 27.5, 1)
    fanout(u2, [("1", 12.0), ("2", 13.5), ("3", 15.0), ("4", 16.5)], 69.5, 63.0, -1)
    fanout(u2, [("8", 14.5), ("7", 15.5), ("6", 16.5), ("5", 17.5)], 78.5, 87.0, 1)

    # Power and ground on B.Cu of the rigid islands, joined through the bridge.
    track(board, nets["VCC"], B_CU, [(5, 11.2), (6.5, 9.7), (24, 9.7), (24, 16.5), (27.5, 16.5)], 0.3)
    via(board, nets["GND"], 15.525, 18.4)
    track(board, nets["GND"], B_CU, [(5, 13.74), (7.5, 13.74), (12.16, 18.4), (15.525, 18.4)], 0.3)
    track(board, nets["GND"], B_CU, [(15.525, 18.4), (27.1, 18.4), (27.5, 18.0)], 0.3)
    track(board, nets["GND"], F_CU, [(15.525, 18.4), (15.525, 16.905)], 0.3)
    via(board, nets["GND"], 75.8, 10.0)
    track(board, nets["GND"], B_CU, [(63, 18), (64, 19), (80, 19), (80, 10), (75.8, 10)], 0.3)
    track(board, nets["GND"], F_CU, [(75.8, 10), (75.8, 8.5), (74.775, 8.5)], 0.3)
    via(board, nets["VCC"], 72.3, 7.3)
    track(board, nets["VCC"], F_CU, [(73.225, 8.5), (73.225, 7.3), (72.3, 7.3)], 0.3)
    track(board, nets["VCC"], B_CU, [(72.3, 7.3), (66.5, 7.3), (66.5, 16.5), (63, 16.5)], 0.3)

    # Tail: ZIF fingers on In1 exposed by the top coverlay window, 1.0 mm pitch.
    for name, y in zip(["D0", "D1", "D2", "D3"], FINGERS_Y):
        via(board, nets[name], 87.0, y)
        track(board, nets[name], IN1_CU, [(87.0, y), (119.0, y)], 0.25)
        track(board, nets[name], IN1_CU, [(119.0, y), (124.3, y)], 0.6)

    # DRC TEST 1: buried In1-In2 via inside bend B2's keepout, with a stub (also no teardrop).
    via(board, nets["BENDVIA"], 51.2, 10.9, pcb.In1_Cu, pcb.In2_Cu)
    track(board, nets["BENDVIA"], IN1_CU, [(51.2, 10.9), (55.0, 10.9)], 0.2)
    # DRC TEST 2: In2 jog crossing B2 at 45 degrees.
    track(board, nets["JOG"], IN2_CU, [(45, 19.4), (49.2, 19.4), (51.4, 17.2), (56, 17.2)], 0.2)
    # DRC TEST 3: In1 and In2 tracks stacked on top of each other across B1.
    track(board, nets["IBEAM_A"], IN1_CU, [(31, 19.0), (40, 19.0)], 0.3)
    track(board, nets["IBEAM_B"], IN2_CU, [(31, 19.0), (40, 19.0)], 0.3)

    # Numbered markers at each intentional violation plus a legend below the board.
    def note(text, x, y, size, left=False):
        t = pcb.PCB_TEXT(board)
        t.SetText(text)
        t.SetLayer(pcb.Cmts_User)
        t.SetPosition(pt(x, y))
        t.SetTextSize(pcb.VECTOR2I(mm(size), mm(size)))
        t.SetTextThickness(mm(size * 0.15))
        if left:
            t.SetHorizJustify(pcb.GR_TEXT_H_ALIGN_LEFT)
        board.Add(t)

    note("Intentional flex DRC violations:", 0, 33, 1.0, True)
    for i, (num, (x, y), text) in enumerate(DRC_TESTS):
        note(num, x, y, 0.8)
        note(f"{num}: {text}", 0, 35 + 1.6 * i, 0.9, True)

    title = board.GetTitleBlock()
    title.SetTitle("Backplane rigid-flex fabrication fixture")
    title.SetRevision("A")

    out.mkdir(parents=True, exist_ok=True)
    filename = out / "rigid_flex_fixture.kicad_pcb"
    pcb.SaveBoard(str(filename), board)
    filename.with_suffix(".kicad_pro").write_text(json.dumps(
        # ZIF fingers end at the board edge and the intentional DRC test stubs end
        # in open space by design; keep the DRC list focused on the flex checks.
        {"board": {"design_settings": {"rules": {"min_copper_edge_clearance": 0.3},
                                       "rule_severities": {"track_dangling": "ignore",
                                                           "via_dangling": "ignore"}}},
         "meta": {"filename": filename.with_suffix(".kicad_pro").name, "version": 3}}, indent=2) + "\n")
    structure = {"schema_version": 1, "stacks": STACKS, "regions": REGIONS, "boundaries": [],
                 "region_seeds": [], "stiffeners": STIFFENERS, "coverlays": COVERLAYS, "bends": BENDS,
                 "films": FILMS, "flex_rules": RULES}
    companion = {"format": "backplane-kicad-metadata", "version": 2,
                 "extensions": {"root": {"board_structure": structure}}}
    Path(str(filename) + ".backplane.json").write_text(json.dumps(companion, indent=2) + "\n")
    return filename


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    print(make(parser.parse_args().output.resolve()))
