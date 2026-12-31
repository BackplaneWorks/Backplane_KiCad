#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Check the packaged project manager's recovery decision after headless IPC saves (#52).

Uses the Xvfb and IPC dependencies of backplane-embed-x11-check.py, plus Git.
"""

import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from google.protobuf.empty_pb2 import Empty

from backplane_embed_test_support import IpcSession, Session, wait_for


def git(folder, *args, **kwargs):
    return subprocess.check_output(["git", "-C", folder, *args], **kwargs)


def seed(api, project, document):
    """Last_Save < Autosave, with the original disk file older than both."""
    history = project / ".history"
    history.mkdir()
    git(history, "init", "-q")
    git(history, "config", "user.name", "Test")
    git(history, "config", "user.email", "test@example.com")
    now = int(time.time())
    os.utime(document, (now - 90, now - 90))
    copy = history / document.name
    shutil.copyfile(document, copy)

    def snapshot(title, at):
        git(history, "add", copy.name)
        git(history, "commit", "-qm", title, env=dict(os.environ, GIT_COMMITTER_DATE=f"@{at} +0000"))

    snapshot("Save", now - 60)
    git(history, "tag", "Last_Save_" + document.suffix[-3:])
    save(api, copy, "Unsaved")
    snapshot("Autosave", now - 30)


def save(api, document, value):
    commands = api.module("common.commands.project_commands")
    editor = api.module("common.commands.editor_commands")
    types = api.module("common.types.base_types")
    kind = types.DOCTYPE_PCB if document.suffix == ".kicad_pcb" else types.DOCTYPE_SCHEMATIC
    doc = api.request(commands.OpenDocument(type=kind, path=str(document)),
                      commands.OpenDocumentResponse).document
    title = api.request(editor.GetTitleBlockInfo(document=doc), types.TitleBlockInfo)
    title.title = value
    api.request(editor.SetTitleBlockInfo(document=doc, title_block=title), Empty)
    api.request(commands.SaveDocument(document=doc), Empty)
    api.request(commands.CloseDocument(document=doc), Empty)
    assert value.encode() in document.read_bytes()


def verify(args, project, document, recover):
    case = document.suffix[1:] + ("-unsaved" if recover else "-saved")
    with Session(args.kicad, args.out / case, project, wait_ready=False) as session:
        def prompted():
            return any(title == "Recover Unsaved Changes" for _, title in session.watcher.seen.copy().values())

        wait_for(lambda: session.ready or prompted() or session.kicad_process.poll() is not None, 30)
        if prompted():
            session.shot("recovery")
        assert prompted() == recover, f"{case}: unexpected recovery decision, {session.watcher.seen}"
        if not recover:
            assert session.ready, f"{case}: embedded manager failed to start"
            history = session.project_dir / ".history"
            assert git(history, "rev-parse", "HEAD") == git(history, "rev-parse", "Last_Save_project")
            assert (session.project_dir / document.name).read_bytes() == document.read_bytes()
            assert git(history, "show", "HEAD:" + document.name) == document.read_bytes()
    print("PASS", case, flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("kicad", type=Path)
    parser.add_argument("kicad_cli", type=Path)
    parser.add_argument("--out", type=Path, default=Path("embed-recovery-out"))
    args = parser.parse_args()
    os.environ["LC_ALL"] = "C"
    source = Path(__file__).resolve().parents[1] / "qa/data/libraries/test_project"
    with tempfile.TemporaryDirectory() as work:
        for ext in ("kicad_pcb", "kicad_sch"):
            project = Path(work) / ext
            shutil.copytree(source, project)
            document = project / ("test_project." + ext)
            with IpcSession(args.kicad_cli) as api:
                seed(api, project, document)
            # Session copies its input, so both opens start with the same autosave.
            verify(args, project, document, recover=True)
            with IpcSession(args.kicad_cli) as api:
                save(api, document, "Newer IPC save")
            verify(args, project, document, recover=False)


if __name__ == "__main__":
    main()
