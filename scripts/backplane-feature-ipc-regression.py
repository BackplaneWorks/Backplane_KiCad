#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Live IPC regression. Use --require-gpu to disallow skips on a GPU test host."""
import argparse
import collections
import json
import math
from pathlib import Path
import xml.etree.ElementTree as ET

from google.protobuf import descriptor_pb2
from google.protobuf.empty_pb2 import Empty
from backplane_ipc_test_support import IpcSession


def capabilities(api, desc, modules):
    caps = api.module("backplane.capabilities")
    info = api.request(caps.GetCapabilities(), caps.GetCapabilitiesResponse)
    assert {"openems", "rigid-flex", "assembly", "multiboard", "api-descriptor"} <= set(info.capabilities)
    schema = descriptor_pb2.FileDescriptorSet.FromString(desc.read_bytes())
    names = [f"{f.package}.{m.name}" for f in schema.file for m in f.message_type]
    assert len(names) == len(set(names))
    commands = []
    for mod in modules:
        for msg in mod.DESCRIPTOR.message_types_by_name.values():
            assert msg.full_name in names, msg.full_name
            if 'board' in msg.fields_by_name or (mod.DESCRIPTOR.package == "kiapi.backplane"
                                                  and msg.name not in ("AssemblyResponse", "AssemblyCollision")):
                commands.append(msg.full_name)
    missing = set(commands) - set(info.commands)
    assert not missing, missing
    print(f"PASS {info.fork_version} capabilities, {len(commands)} commands and {len(names)} descriptor messages")


def openems(api, mod, board, gpu, gui):
    def call(cls, **kw):
        return api.request(cls(board=board, **kw), mod.OpenEmsResponse)

    devices = call(mod.ListOpenEmsDevices).devices
    assert devices[0].backend == "cpu"
    gpus = [d for d in devices if d.backend == "gpu"]
    print("devices", [(d.name, d.compute_units, d.memory_bytes) for d in devices])
    assert gpus or not gpu, "OpenCL GPU required"
    if gui:
        call(mod.OpenOpenEmsFrame)
    else:
        api.expect_headless_unavailable(mod.OpenOpenEmsFrame(board=board))
    before = call(mod.GetOpenEmsSettings).settings
    bad = api.request_raw(mod.SetOpenEmsSettings(board=board, settings=mod.Settings(points=1)))
    assert bad.status.status == api.envelope.AS_BAD_REQUEST
    assert call(mod.GetOpenEmsSettings).settings == before
    changed = call(mod.SetOpenEmsSettings, settings=mod.Settings(
        backend="cpu", cpu_threads=2, start_ghz=0.2, stop_ghz=6, points=11, cell_mm=2,
        padding_mm=1, boundary="mur", end_criteria_db=-55, excitation="gaussian",
        max_timesteps=500, auto_ports=True))
    assert changed.devices[0].selected
    effective = call(mod.GetOpenEmsSettings).settings
    assert effective.backend == "cpu" and effective.auto_ports

    def solve(override):
        r = call(mod.RunOpenEmsSim, overrides=override)
        assert r.backend == override.backend and not r.fallback, r.device_name
        assert r.cell_count == r.nx*r.ny*r.nz > 0 and r.timesteps > 0
        assert r.wall_ms >= r.elapsed_ms > 0 and r.msamples_per_sec > 0 and r.dt_seconds > 0
        assert len(r.ports) == 2 and len(r.frequency_ghz) == 11
        assert len(r.s) == 44 and len(r.zin) == 22 and r.ports[0].z0_ohm > 0
        assert r.field_samples == r.nx*r.ny and r.HasField("field_drive_port")
        assert all(math.isfinite(x) for z in r.zin for x in (z.real_ohm, z.imag_ohm))
        samples = [complex(x.real, x.imag) for x in r.s]
        assert all(math.isfinite(abs(x)) for x in samples)
        assert max(map(abs, samples[2::4])) > 1e-12, "No transmitted signal"
        for x, value in zip(r.s, samples):
            assert abs(x.db - 20*math.log10(max(1e-15, abs(value)))) < 1e-8
            assert math.isfinite(x.phase_deg)
        print(f"{r.device_name}: {r.cell_count} cells, {r.timesteps} steps, {r.elapsed_ms:.3f} ms, "
              f"{r.wall_ms:.3f} ms wall, {r.msamples_per_sec:.2f} MSamples/s, S11={samples[0]}, S21={samples[2]}")
        return samples

    cpu = solve(mod.Settings(backend="cpu"))
    if gpus:
        device = next((d for d in gpus if "5080" in d.name), gpus[0])
        values = solve(mod.Settings(backend="gpu", gpu_index=device.index, gpu_name=device.name))
        delta = max(abs(a-b) for a, b in zip(cpu, values))
        print("CPU vs strict GPU max absolute complex delta", delta)
        assert delta < 0.01, delta
    else:
        print("SKIP no OpenCL device")
    assert call(mod.GetOpenEmsSettings).settings.backend == "cpu"
    xml, ts = api.root / "model.xml", api.root / "model.s2p"
    exported = call(mod.ExportOpenEms, xml_path=str(xml), touchstone_path=str(ts))
    assert exported.xml_path == str(xml) and exported.touchstone_path == str(ts)
    assert "openEMS" in ET.parse(xml).getroot().tag
    assert len([l for l in ts.read_text().splitlines() if l.strip() and l[0] not in "!#"]) == 11
    only = call(mod.ExportOpenEms, xml_path=str(xml), overrides=mod.Settings(ports=exported.ports))
    assert not only.timesteps and len(only.ports) == 2
    a, b = exported.ports
    extra = mod.Port(name="Probe", x_mm=(a.x_mm+b.x_mm)/2, y_mm=(a.y_mm+b.y_mm)/2,
                     signal_layer=a.signal_layer, reference_layer=a.reference_layer, z0_ohm=75)
    three = call(mod.RunOpenEmsSim, overrides=mod.Settings(ports=[a, b, extra], points=5))
    assert len(three.s) == 45 and len(three.zin) == 15 and three.ports[2].z0_ohm == 75
    for f in range(5):
        s33 = three.s[f*9+8]
        reflection = complex(s33.real, s33.imag)
        z = three.zin[f*3+2]
        assert abs(complex(z.real_ohm, z.imag_ohm) - 75*(1+reflection)/(1-reflection)) < 1e-7
    assert call(mod.GetOpenEmsSettings).settings == effective
    print("PASS openEMS settings, overrides, 2- and 3-port matrix, impedance, field and XML/Touchstone")


def flex(api, mod, board, gui):
    def call(cls, **kw):
        return api.request(cls(board=board, **kw), mod.RigidFlexResponse)

    def rect(x, y, size):
        return [mod.Point(x_mm=x+dx, y_mm=y+dy) for dx, dy in ((0, 0), (size, 0), (size, size), (0, size))]

    assert call(mod.SetRigidFlexEnabled, enabled=True).enabled
    z = mod.StackupZone(id="flex", name="Bridge", kind="flex", copper_layers=[0, 2],
                        thickness_mm=0.2, outline=rect(100, 60, 100))
    assert call(mod.CreateStackupZone, zone=z).zones[0].layers[1].material == "Polyimide"
    assert call(mod.UpdateStackupZone, zone=mod.StackupZone(id="flex", name="Ribbon")).zones[0].name == "Ribbon"
    if gui:
        coedit = api.module("backplane.coedit")
        changes = api.request(coedit.GetChanges(doc="pcb"), coedit.GetChangesResponse)
        change = changes.changes[-1]
        assert change.actor == api.client_name, change
        undo = api.request(coedit.UndoAgentChange(document=board, seq=change.seq), coedit.UndoAgentChangeResponse)
        assert undo.undone and call(mod.GetRigidFlexState).zones[0].name == "Bridge", undo
        print("PASS GUI construction edit attribution and undo")
    for kind in ("coverlay", "stiffener"):
        call(mod.CreateStackupZone, zone=mod.StackupZone(id=kind, kind=kind, name=kind, material="PI",
             thickness_mm=0.1, region_id="flex", top=False, outline=rect(136, 95, 10)))
    assert len(call(mod.ListStackupZones).zones) == 3
    b = mod.BendLine(id="hinge", region_id="flex", start=mod.Point(x_mm=141.605, y_mm=70),
                     end=mod.Point(x_mm=141.605, y_mm=150), angle_deg=90, radius_mm=2)
    call(mod.CreateBendLine, bend=b)
    call(mod.UpdateBendLine, bend=mod.BendLine(id="hinge", angle_deg=-60, moving_side_left=False))
    assert call(mod.ListBendLines).bends[0].angle_deg == -60
    assert api.request_raw(mod.DeleteStackupZone(board=board, id="flex")).status.status == api.envelope.AS_BAD_REQUEST
    assert len(call(mod.GetRigidFlexState).zones) == 3
    state = call(mod.SetFoldPreview, folded=True, fraction=0.5, open_if_needed=gui)
    assert state.folded and state.viewer_open == gui and state.bends[0].preview_angle_deg == -30
    assert call(mod.SetFoldPreview, bend_id="hinge", angle_deg=-15).bends[0].preview_angle_deg == -15
    assert not call(mod.SetFoldPreview, folded=False).folded
    call(mod.CreateStackupZone, zone=mod.StackupZone(id="outer", kind="stiffener", material="PI",
         thickness_mm=0.1, region_id="flex", top=False, outline=rect(144, 95, 5)))
    drc = call(mod.RunRigidFlexDrc, min_radius_mm=3)
    codes = collections.Counter(v.code for v in drc.violations)
    assert codes["flex_min_bend_radius"] == 1 and any("stiffener" in c for c in codes), codes
    assert any(v.code == "flex_bend_keepout" and v.item_ids for v in drc.violations), codes
    call(mod.UpdateStackupZone, zone=mod.StackupZone(id="outer", top=True))
    opposite = call(mod.RunRigidFlexDrc, min_radius_mm=3)
    assert codes["flex_stiffener_clearance"] == 1 + sum(
        v.code == "flex_stiffener_clearance" for v in opposite.violations)
    call(mod.DeleteStackupZone, id="outer")
    assert not call(mod.SetRigidFlexEnabled, enabled=False).enabled
    assert not call(mod.RunRigidFlexDrc).violations
    if not gui:
        project = api.module("common.commands.project_commands")
        api.request(project.SaveDocument(document=board), Empty)
        api.request(project.CloseDocument(document=board), Empty)
        path = api.root / "demo/ecc83-pp.kicad_pcb"
        board.CopyFrom(api.request(project.OpenDocument(type=board.type, path=str(path)),
                                   project.OpenDocumentResponse).document)
        assert not call(mod.GetRigidFlexState).enabled
        print("PASS disabled construction save and reopen")
    restored = call(mod.SetRigidFlexEnabled, enabled=True)
    assert len(restored.bends) == 1 and len(restored.zones) == 3
    editor = api.module("common.commands.editor_commands")
    header = api.module("common.types.base_types").ItemHeader(document=board)
    tx = api.request(editor.BeginCommit(header=header), editor.BeginCommitResponse)
    raw = api.request_raw(mod.DeleteBendLine(board=board, id="hinge"))
    assert raw.status.status in (api.envelope.AS_BAD_REQUEST, api.envelope.AS_BUSY)
    api.request(editor.EndCommit(header=header, id=tx.id, action=editor.CMA_DROP), editor.EndCommitResponse)
    call(mod.DeleteBendLine, id="hinge")
    for kind in ("coverlay", "stiffener", "flex"):
        call(mod.DeleteStackupZone, id=kind)
    final = call(mod.GetRigidFlexState)
    assert not final.zones and not final.bends
    print("PASS rigid-flex CRUD, transaction isolation, preview and DRC", dict(codes))


def multiboard(api, mod, board, gui):
    root = api.copy_project("demos/multiboard-mezzanine", "system")
    sch = str(root / "system.kicad_mbsch")
    asm = str(root / "system.kicad_mbasm")

    def call(cls, path=sch, **kw):
        return api.request(cls(board=board, path=path, **kw), mod.MultiBoardResponse)

    if gui:
        for path in [sch, asm]:
            call(mod.OpenMultiBoardEditor, path)
    else:
        api.expect_headless_unavailable(mod.OpenMultiBoardEditor(board=board, path=sch))
    src = call(mod.GetMultiBoard).source
    report = call(mod.ValidateMultiBoard)
    for name in ("erc_json", "import_diff_json", "push_diff_json", "netlist_json", "bom_json"):
        json.loads(getattr(report, name))
    changed = call(mod.EditMultiBoard, edits=[mod.Edit(kind="pin", action="update", module_id="sensor_mezzanine",
                   entry="J1", id="3", record='(pin "3" "Pin_3" "STALE" bidirectional -1.27 2.54)')])
    diff = call(mod.ValidateMultiBoard, source=changed.source).import_diff_json
    ids = [a["id"] for a in json.loads(diff)["actions"] if a["target"] == "J1.3" and a["module"] == "sensor_mezzanine"]
    preview = call(mod.ApplyMultiBoardEco, source=changed.source, expected_diff_json=diff, action_ids=ids)
    assert 'STALE' not in preview.source and call(mod.GetMultiBoard).source == src
    print("PASS selected import ECO, staged without saving")
    conflict = call(mod.ValidateMultiBoard, str(root / "system_conflicts.kicad_mbsch"))
    assert conflict.erc_json != report.erc_json
    records = [
        dict(kind="module", id="test", record='(module "test" (title "test"))'),
        dict(kind="entry", module_id="test", id="J", record='(entry "J")'),
        dict(kind="pin", module_id="test", entry="J", id="1", record='(pin "1" "S" "SIG" passive 1 1)'),
        dict(kind="connection", id="C", record='(connection "C" (from "test" "J") (to "motherboard" "J1"))')]
    edits = [mod.Edit(action="create", **r) for r in records]
    result = call(mod.EditMultiBoard, edits=edits, save=True, expected_source=src)
    assert 'module "test"' in result.source and result.source == call(mod.GetMultiBoard).source
    stale = api.request_raw(mod.EditMultiBoard(board=board, path=sch, save=True, expected_source=src))
    assert stale.status.status == api.envelope.AS_BAD_REQUEST
    ops = [mod.Edit(action="update", **r) for r in records[2:]]
    ops += [mod.Edit(kind="connection", id="C", action="auto_map"),
            mod.Edit(kind="connection", id="CONN_1", action="swap", row_a=0, row_b=1),
            mod.Edit(kind="connection", id="CONN_1", action="reverse")]
    assert "pin_map" in call(mod.EditMultiBoard, edits=ops).source
    delete = [mod.Edit(action="delete", **{k:v for k,v in r.items() if k != "record"}) for r in reversed(records)]
    assert call(mod.EditMultiBoard, edits=delete, save=True).source == src
    resolved = call(mod.EditMultiBoard, asm, edits=[mod.Edit(action="resolve")])
    assert len(json.loads(resolved.manifest_json)["instances"]) == 3
    validation = call(mod.ValidateMultiBoard, asm, source=resolved.source)
    assert validation.alignment and not validation.collisions
    duplicate = mod.Edit(kind="instance", action="create", id="overlap",
                         record='(board_instance "overlap" (pcb "motherboard/motherboard.kicad_pcb"))')
    overlapping = call(mod.EditMultiBoard, asm, source=resolved.source, edits=[duplicate])
    hits = call(mod.ValidateMultiBoard, asm, source=overlapping.source).collisions
    assert any(c.first_component == c.second_component == "BOARD" and c.clearance_mm < 0 for c in hits)
    print("PASS simulated overlap detected", len(hits), "collisions")
    legacy = api.module("backplane.assembly")
    converted = api.request(legacy.GetAssembly(path=asm), legacy.AssemblyResponse)
    assert len(json.loads(converted.manifest_json)["instances"]) == 3
    print("PASS multi-board CRUD, stale-write refusal, mapping, ERC/ECO, BOM, netlist, mates,",
          len(validation.alignment), "alignments,", len(validation.collisions), "collisions")

    if not gui:
        project = api.module("common.commands.project_commands")
        types = api.module("common.types.base_types")
        path = root / "sensor_mezzanine/sensor_mezzanine.kicad_pcb"
        patch = mod.Edit(kind="connection", action="update", id="CONN_1", record=(
            '(connection "CONN_1" (from "motherboard" "J1") (to "sensor_mezzanine" "J1") '
            '(pin_map "3" "3" (from_net "SPI_SCK") (to_net "SPI_SCK") (system_net "SCK_TEST")))'))
        source = call(mod.EditMultiBoard, edits=[patch]).source
        diff = call(mod.ValidateMultiBoard, source=source).push_diff_json
        ids = [a["id"] for a in json.loads(diff)["actions"] if a["new_value"] == "SCK_TEST"]
        assert len(ids) == 1
        eco = mod.ApplyMultiBoardEco(board=board, path=sch, source=source, push_to_board=True,
                                     expected_diff_json=diff, action_ids=ids)
        assert api.request_raw(eco).status.status == api.envelope.AS_BAD_REQUEST
        # The headless server owns one project. Target the child's own session.
        with IpcSession(api.cli, client_name=api.client_name) as child_api:
            child = child_api.request(project.OpenDocument(type=types.DOCTYPE_PCB, path=str(path)),
                                project.OpenDocumentResponse).document
            eco.board.CopyFrom(child)
            child_api.request(eco, mod.MultiBoardResponse)
            assert child_api.request_raw(eco).status.status == api.envelope.AS_BAD_REQUEST
            editor = api.module("common.commands.editor_commands")
            enums = api.module("common.types.enums")
            pcb = api.module("board.board_types")
            items = child_api.request(editor.GetItems(header=types.ItemHeader(document=child),
                                types=[enums.KOT_PCB_FOOTPRINT]), editor.GetItemsResponse)
            pad, fp = pcb.Pad(), pcb.FootprintInstance()
            assert any(p.Unpack(pad) and pad.net.name == "SCK_TEST"
                       for it in items.items if it.Unpack(fp) for p in fp.definition.items)
            assert "SCK_TEST" not in path.read_text()
        print("PASS active child PCB ECO, stale and wrong-board rejection, disk unchanged")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cli", type=Path)
    parser.add_argument("descriptor", type=Path)
    parser.add_argument("--require-gpu", action="store_true")
    parser.add_argument("--socket", type=Path, help="Only attach to a disposable GUI test project")
    args = parser.parse_args()
    with IpcSession(args.cli, api_socket=args.socket, client_name="agent:pcb-feature-test") as api:
        project = api.module("common.commands.project_commands")
        types = api.module("common.types.base_types")
        if args.socket:
            editor = api.module("common.commands.editor_commands")
            board = api.request(editor.GetOpenDocuments(type=types.DOCTYPE_PCB),
                                editor.GetOpenDocumentsResponse).documents[0]
        else:
            root = api.copy_project("demos/ecc83", "demo")
            board = api.request(project.OpenDocument(type=types.DOCTYPE_PCB, path=str(root / "ecc83-pp.kicad_pcb")),
                                project.OpenDocumentResponse).document
        em, rf, mb, legacy = [api.module("backplane."+name)
                              for name in ("openems", "rigid_flex", "multiboard", "assembly")]
        capabilities(api, args.descriptor, (em, rf, mb, legacy))
        openems(api, em, board, args.require_gpu, bool(args.socket))
        flex(api, rf, board, bool(args.socket))
        multiboard(api, mb, board, bool(args.socket))


if __name__ == "__main__":
    main()
