#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Unit tests for scripts/backplane-verify-release-assets.py."""

import hashlib
import importlib.util
import io
import json
import sys
import tarfile
import tempfile
import zipfile
from pathlib import Path

SCRIPT = Path(__file__).resolve().parent / "backplane-verify-release-assets.py"
SPEC = importlib.util.spec_from_file_location("verify_release_assets", SCRIPT)
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)

VERSION = "10.99.0-bp.13.6"
COMMIT = "463b149b14c1f610cbb5911bc352c14fc0bd53c9"


def make_manifest(platform: str, version: str = VERSION, commit: str = COMMIT) -> bytes:
    return json.dumps(
        {
            "version": version,
            "platform": platform,
            "sourceCommit": commit,
            "capabilities": ["api-server"],
        }
    ).encode("utf-8")


def write_targz(path: Path, members: dict[str, bytes]) -> None:
    with tarfile.open(path, "w:gz") as tf:
        for name, data in members.items():
            info = tarfile.TarInfo(name=name)
            info.size = len(data)
            tf.addfile(info, io.BytesIO(data))


def write_zip(path: Path, members: dict[str, bytes]) -> None:
    with zipfile.ZipFile(path, "w") as zf:
        for name, data in members.items():
            zf.writestr(name, data)


def write_sums(directory: Path) -> None:
    lines = []
    for p in sorted(directory.iterdir()):
        if p.is_file() and p.name != "SHA256SUMS":
            digest = hashlib.sha256(p.read_bytes()).hexdigest()
            lines.append(f"{digest}  {p.name}")
    (directory / "SHA256SUMS").write_text("\n".join(lines) + "\n", encoding="utf-8")


def populate_complete_release(directory: Path, extra: tuple = ()) -> None:
    for platform, ext in MOD.REQUIRED_PLATFORMS + extra:
        root = f"backplane-kicad-{platform}-{VERSION}"
        manifest = make_manifest(platform)
        if ext == "zip":
            write_zip(directory / f"{root}.zip", {f"{root}/manifest.json": manifest})
        else:
            write_targz(directory / f"{root}.tar.gz", {f"{root}/manifest.json": manifest})
        write_targz(directory / f"{root}-source.tar.gz", {f"{root}-source/README": b"src"})
    for lib in (
        "backplane-kicad-library-2026.11.17.tar.gz",
        "kicad-symbols-10.0.6-source.tar.gz",
        "kicad-footprints-10.0.6-source.tar.gz",
        "kicad-packages3D-10.0.6-source.tar.gz",
        "kicad-templates-10.0.6-source.tar.gz",
    ):
        write_targz(directory / lib, {"README": b"lib"})
    write_sums(directory)


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)

        # 1. Complete 3-platform release passes.
        ok_dir = root / "ok"
        ok_dir.mkdir()
        populate_complete_release(ok_dir)
        errs = MOD.verify_release_dir(ok_dir, VERSION, expected_commit=COMMIT)
        assert not errs, f"expected clean pass, got {errs}"

        # 2. Missing Linux fails.
        no_linux = root / "no-linux"
        no_linux.mkdir()
        populate_complete_release(no_linux)
        (no_linux / f"backplane-kicad-linux-x86_64-{VERSION}.tar.gz").unlink()
        write_sums(no_linux)
        errs = MOD.verify_release_dir(no_linux, VERSION, expected_commit=COMMIT)
        assert any("linux-x86_64" in e for e in errs), errs

        # 3. Missing macOS fails.
        no_macos = root / "no-macos"
        no_macos.mkdir()
        populate_complete_release(no_macos)
        (no_macos / f"backplane-kicad-darwin-arm64-{VERSION}.tar.gz").unlink()
        write_sums(no_macos)
        errs = MOD.verify_release_dir(no_macos, VERSION, expected_commit=COMMIT)
        assert any("darwin-arm64" in e for e in errs), errs

        # 4. Missing Windows fails.
        no_win = root / "no-win"
        no_win.mkdir()
        populate_complete_release(no_win)
        (no_win / f"backplane-kicad-windows-x86_64-{VERSION}.zip").unlink()
        write_sums(no_win)
        errs = MOD.verify_release_dir(no_win, VERSION, expected_commit=COMMIT)
        assert any("windows-x86_64" in e for e in errs), errs

        # 5. Mismatched commit SHA fails.
        bad_sha = root / "bad-sha"
        bad_sha.mkdir()
        populate_complete_release(bad_sha)
        errs = MOD.verify_release_dir(bad_sha, VERSION, expected_commit="0" * 40)
        assert any("sourceCommit" in e for e in errs), errs

        # 6. Corrupted SHA256SUMS fails.
        bad_sum = root / "bad-sum"
        bad_sum.mkdir()
        populate_complete_release(bad_sum)
        sums = (bad_sum / "SHA256SUMS").read_text(encoding="utf-8")
        (bad_sum / "SHA256SUMS").write_text("0" * 64 + sums[64:], encoding="utf-8")
        errs = MOD.verify_release_dir(bad_sum, VERSION, expected_commit=COMMIT)
        assert any("digest mismatch" in e for e in errs), errs

        # 7. linux-aarch64 is optional (no archive above passes); with it, it is checked like the rest.
        arm = (("linux-aarch64", "tar.gz"),)
        with_arm = root / "with-arm"
        with_arm.mkdir()
        populate_complete_release(with_arm, arm)
        errs = MOD.verify_release_dir(with_arm, VERSION, expected_commit=COMMIT)
        assert not errs, f"expected clean pass with linux-aarch64, got {errs}"
        arm_no_src = root / "arm-no-source"
        arm_no_src.mkdir()
        populate_complete_release(arm_no_src, arm)
        (arm_no_src / f"backplane-kicad-linux-aarch64-{VERSION}-source.tar.gz").unlink()
        write_sums(arm_no_src)
        errs = MOD.verify_release_dir(arm_no_src, VERSION, expected_commit=COMMIT)
        assert any("linux-aarch64" in e and "-source.tar.gz" in e for e in errs), errs
        arm_wrong = root / "arm-wrong-platform"
        arm_wrong.mkdir()
        populate_complete_release(arm_wrong, arm)
        r = f"backplane-kicad-linux-aarch64-{VERSION}"
        write_targz(arm_wrong / f"{r}.tar.gz", {f"{r}/manifest.json": make_manifest("linux-x86_64")})
        write_sums(arm_wrong)
        errs = MOD.verify_release_dir(arm_wrong, VERSION, expected_commit=COMMIT)
        assert any("platform='linux-x86_64'" in e for e in errs), errs

        # 8. "./<name>" lines, as the builds' sha256sum ./*.tar.gz writes them, pass.
        dot = root / "dot-slash"
        dot.mkdir()
        populate_complete_release(dot, arm)
        sums = (dot / "SHA256SUMS").read_text(encoding="utf-8").splitlines()
        (dot / "SHA256SUMS").write_text("\n".join(l[:66] + "./" + l[66:] for l in sums) + "\n", encoding="utf-8")
        errs = MOD.verify_release_dir(dot, VERSION, expected_commit=COMMIT)
        assert not errs, f"expected ./ names to pass, got {errs}"

    print("PASS backplane-verify-release-assets-test")
    return 0


if __name__ == "__main__":
    sys.exit(main())
