#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Verify that a Backplane_KiCad release contains complete, verified Linux, macOS, and Windows assets.

A Backplane_KiCad release MUST NOT be published unless Linux (linux-x86_64),
macOS (darwin-arm64), and Windows (windows-x86_64) runtime archives, their
matching source archives, the pinned library source tarballs, and a verified
SHA256SUMS manifest are all present and consistent. Linux on ARM64 (linux-aarch64) is
optional: when either of its archives is there, both are checked as a required platform's.

Usage:
  python3 scripts/backplane-verify-release-assets.py <release-dir> \\
      --version 10.99.0-bp.13.6 [--expected-commit <40-hex-sha>] [--skip-manifest-check]
"""

import argparse
import hashlib
import json
import re
import sys
import tarfile
import zipfile
from pathlib import Path

REQUIRED_PLATFORMS = (
    ("linux-x86_64", "tar.gz"),
    ("darwin-arm64", "tar.gz"),
    ("windows-x86_64", "zip"),
)

# Checked like a required platform when the release has either of its archives (Backplane #1871).
OPTIONAL_PLATFORMS = (
    ("linux-aarch64", "tar.gz"),
)

REQUIRED_LIBRARY_GLOBS = (
    "backplane-kicad-library-*.tar.gz",
    "kicad-symbols-*-source.tar.gz",
    "kicad-footprints-*-source.tar.gz",
    "kicad-packages3D-*-source.tar.gz",
    "kicad-templates-*-source.tar.gz",
)

SHA256_LINE = re.compile(r"^([0-9a-f]{64})  (.+)$")


def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def read_manifest_from_archive(archive: Path, expected_root: str) -> dict:
    member_name = f"{expected_root}/manifest.json"
    if archive.name.endswith(".zip"):
        with zipfile.ZipFile(archive, "r") as zf:
            try:
                raw = zf.read(member_name)
            except KeyError as exc:
                raise ValueError(f"{archive.name}: missing {member_name}") from exc
    else:
        with tarfile.open(archive, "r:gz") as tf:
            try:
                member = tf.getmember(member_name)
            except KeyError as exc:
                raise ValueError(f"{archive.name}: missing {member_name}") from exc
            extracted = tf.extractfile(member)
            if extracted is None:
                raise ValueError(f"{archive.name}: {member_name} is not a regular file")
            raw = extracted.read()
    return json.loads(raw.decode("utf-8"))


def verify_release_dir(
    release_dir: Path,
    version: str,
    expected_commit: str | None = None,
    check_manifests: bool = True,
) -> list[str]:
    errors: list[str] = []
    if not release_dir.is_dir():
        return [f"release directory does not exist: {release_dir}"]

    # 1. Verify all three required platforms (runtime archive + matching source archive).
    present_files = {p.name: p for p in release_dir.iterdir() if p.is_file()}
    optional = tuple(
        (platform, ext) for platform, ext in OPTIONAL_PLATFORMS
        if f"backplane-kicad-{platform}-{version}.{ext}" in present_files
        or f"backplane-kicad-{platform}-{version}-source.tar.gz" in present_files
    )
    for platform, ext in REQUIRED_PLATFORMS + optional:
        root = f"backplane-kicad-{platform}-{version}"
        runtime_name = f"{root}.{ext}"
        source_name = f"{root}-source.tar.gz"

        for asset_name in (runtime_name, source_name):
            asset = present_files.get(asset_name)
            if asset is None:
                errors.append(f"missing required {platform} asset: {asset_name}")
            elif asset.stat().st_size == 0:
                errors.append(f"empty required {platform} asset: {asset_name}")

        runtime_path = present_files.get(runtime_name)
        if check_manifests and runtime_path is not None and runtime_path.stat().st_size > 0:
            try:
                manifest = read_manifest_from_archive(runtime_path, root)
            except Exception as exc:
                errors.append(str(exc))
            else:
                if manifest.get("version") != version:
                    errors.append(
                        f"{runtime_name}: manifest.json version={manifest.get('version')!r}, want {version!r}"
                    )
                if manifest.get("platform") != platform:
                    errors.append(
                        f"{runtime_name}: manifest.json platform={manifest.get('platform')!r}, want {platform!r}"
                    )
                if expected_commit and manifest.get("sourceCommit") != expected_commit:
                    errors.append(
                        f"{runtime_name}: manifest.json sourceCommit={manifest.get('sourceCommit')!r}, "
                        f"want {expected_commit!r}"
                    )
                if not manifest.get("capabilities"):
                    errors.append(f"{runtime_name}: manifest.json has no capabilities")

    # 2. Verify required library source tarballs.
    for pattern in REQUIRED_LIBRARY_GLOBS:
        matches = sorted(release_dir.glob(pattern))
        if not matches:
            errors.append(f"missing required library source tarball matching {pattern}")
        elif any(m.stat().st_size == 0 for m in matches):
            errors.append(f"empty library source tarball matching {pattern}")

    # 3. Verify SHA256SUMS covers every non-SHA256SUMS asset exactly and matches on disk.
    sums_path = present_files.get("SHA256SUMS")
    if sums_path is None:
        errors.append("missing SHA256SUMS")
        return errors

    expected_assets = sorted(name for name in present_files if name != "SHA256SUMS")
    seen_sums: dict[str, str] = {}
    for lineno, raw_line in enumerate(sums_path.read_text(encoding="utf-8").splitlines(), start=1):
        if not raw_line.strip():
            continue
        match = SHA256_LINE.match(raw_line)
        if not match:
            errors.append(f"SHA256SUMS:{lineno}: malformed line: {raw_line!r}")
            continue
        # sha256sum ./*.tar.gz (the build) writes "./<name>"; sha256sum -c and the hub (install.rs sum_for) read it as <name>
        digest, name = match.group(1), match.group(2).lstrip("*").removeprefix("./")
        if name in seen_sums:
            errors.append(f"SHA256SUMS:{lineno}: duplicate entry for {name}")
            continue
        seen_sums[name] = digest

    for name in expected_assets:
        if name not in seen_sums:
            errors.append(f"SHA256SUMS: missing entry for {name}")
            continue
        actual = sha256_file(present_files[name])
        if actual != seen_sums[name]:
            errors.append(f"SHA256SUMS: digest mismatch for {name}: file={actual}, SHA256SUMS={seen_sums[name]}")

    for name in sorted(set(seen_sums) - set(expected_assets)):
        errors.append(f"SHA256SUMS: lists file not present in release directory: {name}")

    return errors


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("release_dir", type=Path)
    parser.add_argument("--version", required=True, help="Backplane KiCad version, e.g. 10.99.0-bp.13.6")
    parser.add_argument("--expected-commit", help="40-hex commit SHA every platform manifest.json must match")
    parser.add_argument("--skip-manifest-check", action="store_true", help="skip inspecting manifest.json inside archives")
    args = parser.parse_args()

    errors = verify_release_dir(
        args.release_dir,
        version=args.version,
        expected_commit=args.expected_commit,
        check_manifests=not args.skip_manifest_check,
    )
    if errors:
        for err in errors:
            print(f"FAIL: {err}", file=sys.stderr)
        return 1
    print(
        f"PASS: verified Linux, macOS, and Windows release assets + library sources + SHA256SUMS "
        f"for {args.version}"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main())
