# Multi-board design

Altium-style multi-board design for KiCad: a **system schematic** that wires the connectors of
several child KiCad projects together, a **3D assembly** that mates those boards connector to
connector, and the checks and change orders that keep both in step with the child boards.

Child `.kicad_pro` / `.kicad_sch` / `.kicad_pcb` files stay in upstream format; everything
multi-board lives in two KiCad-style S-expression files.

## Files

### `.kicad_mbsch` — system schematic

```
(kicad_mbsch
	(version 20261208)
	(generator "kicad")
	(name "Sensor system")
	(module                                  ; one child board
		(uuid "...")
		(name "MAIN")                        ; designator on the sheet
		(project "main/main.kicad_pro")     ; relative to this file
		(at 20 30)                           ; sheet position, mm
		(width 62)
		(entry                               ; board entry snapshot (Import Changes)
			(ref "J2")
			(footprint "Connector_PinSocket_2.54mm:PinSocket_2x05_P2.54mm_Vertical")
			(value "MEZZANINE")
			(side top)
			(at 138 100 0)                   ; board coordinates, rotation
			(pin "1" "+3V3")
			(pin "2" "GND")
			...
		)
	)
	(connection
		(uuid "...")
		(type cable)                         ; direct | wire | cable | harness
		(from "MAIN" "J3")
		(to "DISPLAY" "J1")
		(harness "JST XH 4-wire, crossed UART")
		(length 150)
		(map "3" "4")                        ; explicit pin map; omitted = 1:1
		(map "4" "3")
	)
)
```

### `.kicad_mbasm` — 3D assembly

```
(kicad_mbasm
	(version 20261208)
	(system "sensor_system.kicad_mbsch")
	(min_board_clearance 1)
	(board (module "DISPLAY") (at 95 -60 30) (rotate 60 0 -90) (visible yes))
	(mate
		(fixed "MAIN" "J2")                  ; this connector stays put
		(moving "SENSOR" "J1")               ; this board is placed onto it
		(standoff 11)                        ; mounting face to mounting face, mm
		(offset 0 0)                         ; in the fixed connector's plane
		(rotate 0)                           ; twist about the mating axis
		(flip no))                           ; yes = mate through the board
)
```

A board that is the moving side of a mate follows its fixed board (chains allowed, cycles
reported); every other board uses its `board` placement (rotation X, then Y, then Z).

Mating frames come from the live footprints: origin at the footprint origin on its mounting face,
Z along the face's outward normal, X along the footprint rotation.  The two faces are turned to
face each other about the Y axis, the same left-right mirror KiCad uses for its mating footprint
pairs (PinHeader pin 2 at +X, PinSocket pin 2 at -X) and for its default footprint flip, so pin N
meets pin N.

## Board entries

A footprint is a board entry when its `Board Entry` field is `yes`, or (without that field) its
reference starts with J, P, CN, X, XS or CON, or it comes from a `Connector*` library, and it has
at least two numbered pads.  Pins carry the child board's pad nets.  Child boards are loaded with
their project (passively, without taking the project lock) so text variables, `${KIPRJMOD}` 3D
model paths and library tables resolve as in the board editor.

## Cross-board ERC

| Check | Severity | Finds |
| --- | --- | --- |
| `pin_count_mismatch` | error | direct/cable connectors with different pin counts |
| `net_name_conflict` | warning | two differently named signals joined (auto-named nets are not conflicts) |
| `power_ground_short` | error | a power net joined to a ground net |
| `power_rail_conflict` | error | two different power rails joined |
| `unconnected_mating_pin` | warning | a pin with a net meets a pin without one, or is left out of the map |
| `stale_child` | warning | the snapshot differs from the child board (run Import Changes) |
| `missing_child` / `missing_entry` / `missing_pin` | error | references that do not resolve |
| `reversed_pinout` | error | the map matches far better mirrored; or, in 3D, mated pins do not meet (with the twist that fixes it) |

3D interference is checked part by part (board bodies and every component solid) with OCCT
booleans after a bounding-box pass.  The two connectors of a mate are reported as `mated`, board
bodies closer than `min_board_clearance` as `board_clearance`, anything else that overlaps as a
`collision` with its volume and location.

## ECO

* **Import Changes** (child boards → system schematic): added/removed entries, footprint and pin
  count changes, per-pin net changes and moved connectors.
* **Update Child Boards** (system schematic → child boards): where a connection joins a named
  net to an auto-named net, the auto-named net is renamed on its board; where it meets a pad with
  no net, that pad is put on the named net.  Conflicts between two user-named nets are left to the
  designer.  Each touched `.kicad_pcb` is loaded, edited and saved once with KiCad's own
  writer, and the snapshot is refreshed from the saved board.  Back-annotate the child
  schematic with Update Schematic from PCB.

Both open a preview with one checkbox per action; only checked actions run.

## User interface

Project Manager: **Tools → Multi-Board Design** (Ctrl+Shift+B, also a launcher button) opens the
project's `.kicad_mbsch` (creating it when missing); `.kicad_mbsch` and `.kicad_mbasm` files show
in the project tree and open on double-click.

The Multi-Board Design window has the **System Schematic** (drag blocks, wheel zoom, double-click a
connection for the Connection Manager) and the **3D Assembly** (orbit/pan/zoom view, board list
with visibility, connector mate controls, placement, interference list, STEP export) tabs, and the
ERC message list below them.  Shortcuts: Ctrl+Shift+M Connection Manager, Ctrl+Shift+E ERC,
Ctrl+Shift+I Import Changes, Ctrl+Shift+U Update Child Boards, Alt+1 / Alt+3 tabs,
Ctrl+Shift+K interference check, Ctrl+Shift+X STEP export.

The 3D view tessellates the solids of KiCad's own STEP export of each child board (with their
XCAF colours) and draws them with a CPU z-buffer renderer (per-pixel lighting, 2x supersampling,
depth-edge outlines); interference volumes are drawn on top in red.

## Command line

```
kicad-cli multiboard erc design.kicad_mbsch [--format report|json] [-o report] [--exit-code-violations]
kicad-cli multiboard erc design.kicad_mbasm         # adds 3D mate and interference checks
kicad-cli multiboard netlist design.kicad_mbsch [-o system.net]
kicad-cli multiboard bom design.kicad_mbsch [-o bom.csv]
kicad-cli multiboard eco design.kicad_mbsch [--update-children] [--apply]
kicad-cli multiboard export-step design.kicad_mbasm -o assembly.step
kicad-cli multiboard render design.kicad_mbasm -o assembly.png [--width --height --yaw --pitch]
```

`eco` without `--apply` only prints the plan.  `export-step` reads the written file back and
reports its solid count.

## Tests

`qa/tests/pcbnew/test_multiboard.cpp` (suite `Multiboard` in `qa_pcbnew`) runs on the fixture in
`qa/data/pcbnew/multiboard`: a motherboard, a sensor mezzanine whose 2x05 header sits on its
bottom side and mates a 2x05 socket, and a display board on a crossed 4-wire JST cable.  The
fixture carries the 3D models it uses (from the KiCad library) under `3dmodels/`.
