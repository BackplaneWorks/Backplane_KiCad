#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Smoke-test that a packaged Linux Backplane KiCad runtime decodes PNG, JPEG and SVG
through its own bundled libgdk_pixbuf-2.0.so.0 and ld-linux-x86-64.so.2, without any
system Glycin loaders or host GDK_PIXBUF_MODULE_FILE.

    backplane-pixbuf-package-check.py <runtime root>

Regression guard for Backplane#2070 and Backplane_KiCad#31.
"""

import argparse
import ctypes
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zlib

# The dynamic loader the runtime bundles, and the computer's own (Backplane's hostlibs.rs host_loader), by this machine's architecture:
# the check runs where the runtime was built.
_MACHINE = os.uname().machine
LD_SO = "ld-linux-aarch64.so.1" if _MACHINE == "aarch64" else "ld-linux-x86-64.so.2"
HOST_LOADER = "/lib/ld-linux-aarch64.so.1" if _MACHINE == "aarch64" else "/lib64/ld-linux-x86-64.so.2"


HOSTLIBS_LEFT_OUT_EXACT = {
    "libc.so.6", "libm.so.6", "libmvec.so.1", "libresolv.so.2", "libpthread.so.0",
    "libdl.so.2", "librt.so.1", "libutil.so.1", "libanl.so.1", "libnsl.so.1",
    "libthread_db.so.1", "libBrokenLocale.so.1", "libc_malloc_debug.so.0",
    "libGL.so.1", "libGLX.so.0", "libEGL.so.1", "libGLdispatch.so.0",
    "libOpenGL.so.0", "libGLESv2.so.2", "libdrm.so.2", "libgbm.so.1",
    "libstdc++.so.6", "libgcc_s.so.1", "libatomic.so.1", "libgomp.so.1",
}


def host_glibc_minor() -> int | None:
    try:
        libc = ctypes.CDLL("libc.so.6")
        libc.gnu_get_libc_version.restype = ctypes.c_char_p
        ver = libc.gnu_get_libc_version().decode("ascii")
        m = re.match(r"^2\.(\d+)", ver)
        return int(m.group(1)) if m else None
    except Exception:
        return None


def bundled_glibc_minor(lib_dir: Path) -> int | None:
    libc = lib_dir / "libc.so.6"
    if not libc.is_file():
        return None
    data = libc.read_bytes()
    nums = [int(m.group(1)) for m in re.finditer(rb"GLIBC_2\.(\d+)", data)]
    return max(nums) if nums else None


def make_png(width: int, height: int) -> bytes:
    """Create a minimal valid RGBA PNG (solid color)."""
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = b"".join(b"\x00" + b"\x20\x80\xe0\xff" * width for _ in range(height))
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    return (
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", ihdr)
        + chunk(b"IDAT", zlib.compress(raw))
        + chunk(b"IEND", b"")
    )


def make_svg(width: int, height: int) -> bytes:
    """Create a valid Adwaita-style SVG with XML declaration."""
    return (
        '<?xml version="1.0" encoding="UTF-8"?>\n'
        f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
        f'viewBox="0 0 {width} {height}">\n'
        f'  <rect x="1" y="1" width="{width - 2}" height="{height - 2}" fill="#3584e4"/>\n'
        '</svg>\n'
    ).encode("utf-8")


# Minimal valid 1x1 JPEG (standard JFIF grayscale/YCbCr).
MINIMAL_1X1_JPEG = bytes.fromhex(
    "ffd8ffe000104a46494600010101004800480000"
    "ffdb004300080606070605080707070909080a0c140d0c0b0b0c1912130f141d1a1f1e1d1a1c1c"
    "20242e2720222c231c1c2837292c30313434341f27393d38323c2e333432"
    "ffc0000b080001000101011100"
    "ffc40014000100000000000000000000000000000009"
    "ffc40014100100000000000000000000000000000000"
    "ffda0008010100003f00d2cf20ffd9"
)


PROBE_C = r"""
#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>

typedef struct { unsigned domain; int code; char *message; } GError;
typedef void *(*new_from_file_fn)(const char *, GError **);
typedef int (*get_dim_fn)(const void *);

int main(int argc, char **argv) {
    if (argc != 4) {
        fprintf(stderr, "usage: probe <image> <expected_w> <expected_h>\n");
        return 2;
    }
    void *h = dlopen("libgdk_pixbuf-2.0.so.0", RTLD_NOW);
    if (!h) {
        fprintf(stderr, "FAIL dlopen libgdk_pixbuf-2.0.so.0: %s\n", dlerror());
        return 1;
    }
    new_from_file_fn load = (new_from_file_fn)dlsym(h, "gdk_pixbuf_new_from_file");
    get_dim_fn get_w = (get_dim_fn)dlsym(h, "gdk_pixbuf_get_width");
    get_dim_fn get_h = (get_dim_fn)dlsym(h, "gdk_pixbuf_get_height");
    if (!load || !get_w || !get_h) {
        fprintf(stderr, "FAIL dlsym gdk_pixbuf symbols missing\n");
        return 1;
    }
    GError *err = NULL;
    void *pb = load(argv[1], &err);
    if (!pb) {
        fprintf(stderr, "FAIL load %s: %s\n", argv[1], err && err->message ? err->message : "(null)");
        return 1;
    }
    int w = get_w(pb);
    int h_px = get_h(pb);
    int ew = atoi(argv[2]);
    int eh = atoi(argv[3]);
    if (w != ew || h_px != eh) {
        fprintf(stderr, "FAIL %s: expected %dx%d, got %dx%d\n", argv[1], ew, eh, w, h_px);
        return 1;
    }
    printf("OK %s (%dx%d)\n", argv[1], w, h_px);
    return 0;
}
"""


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("root", type=Path, help="unpacked Linux Backplane KiCad runtime root")
    args = parser.parse_args()
    root = args.root.resolve(strict=True)
    failures: list[str] = []

    def need(condition: bool, message: str) -> None:
        print(("ok   " if condition else "FAIL ") + message)
        if not condition:
            failures.append(message)

    lib_dir = root / "lib"
    ld_linux = lib_dir / LD_SO
    pixbuf_so = lib_dir / "libgdk_pixbuf-2.0.so.0"
    loaders_cache = lib_dir / "gdk-pixbuf-2.0" / "2.10.0" / "loaders.cache"
    svg_loader_rel = "lib/gdk-pixbuf-2.0/2.10.0/loaders/libpixbufloader_svg.so"
    svg_loader = root / svg_loader_rel

    need(ld_linux.is_file(), f"bundled dynamic linker present ({ld_linux.relative_to(root)})")
    need(pixbuf_so.is_file(), f"bundled libgdk_pixbuf-2.0.so.0 present")

    readelf = subprocess.run(["readelf", "-d", str(pixbuf_so)], text=True, capture_output=True, check=False)
    need(readelf.returncode == 0 and "libglycin" not in readelf.stdout.lower(),
         "libgdk_pixbuf-2.0.so.0 has no libglycin NEEDED dependency")
    glycin_libs = sorted(p.name for p in lib_dir.glob("libglycin*"))
    need(not glycin_libs, f"no libglycin libraries bundled ({', '.join(glycin_libs) or 'none'})")

    need(loaders_cache.is_file(), f"loaders.cache present ({loaders_cache.relative_to(root)})")
    need(svg_loader.is_file(), f"SVG loader present ({svg_loader_rel})")
    if loaders_cache.is_file():
        cache_text = loaders_cache.read_text(encoding="utf-8")
        abs_lines = [l for l in cache_text.splitlines() if l.startswith('"/')]
        need(not abs_lines, f"loaders.cache has no absolute build-host paths ({abs_lines or 'clean'})")
        need(f'"{svg_loader_rel}"' in cache_text, f"loaders.cache references {svg_loader_rel}")

    for wrapper_name in ("kicad", "pcbnew", "eeschema", "kicad-cli"):
        wrapper = root / "bin" / wrapper_name
        if wrapper.is_file():
            text = wrapper.read_text(encoding="utf-8", errors="replace")
            need("unset GDK_PIXBUF_MODULE_FILE" in text,
                 f"bin/{wrapper_name} clears host GDK_PIXBUF_MODULE_FILE")

    cc = shutil.which("cc") or shutil.which("gcc")
    need(cc is not None, f"C compiler available for probe ({cc or 'missing'})")
    if cc and ld_linux.is_file() and pixbuf_so.is_file():
        with tempfile.TemporaryDirectory(prefix="backplane-pixbuf-check-") as tmp:
            tmp_path = Path(tmp)
            probe_c = tmp_path / "probe.c"
            probe_bin = tmp_path / "probe"
            probe_c.write_text(PROBE_C, encoding="utf-8")
            comp = subprocess.run([cc, str(probe_c), "-o", str(probe_bin), "-ldl"],
                                  text=True, capture_output=True, check=False)
            need(comp.returncode == 0, f"compiled pixbuf probe ({comp.stderr.strip() or 'ok'})")

            png_file = tmp_path / "icon.png"
            svg_file = tmp_path / "image-missing.svg"
            jpg_file = tmp_path / "sample.jpg"
            png_file.write_bytes(make_png(16, 16))
            svg_file.write_bytes(make_svg(24, 24))
            jpg_file.write_bytes(MINIMAL_1X1_JPEG)

            cases = [
                ("PNG", png_file, 16, 16),
                ("SVG", svg_file, 24, 24),
                ("JPEG", jpg_file, 1, 1),
            ]
            # Clean environment: no system Glycin loaders, no host shared-mime-info,
            # no GDK_PIXBUF_MODULE_FILE / GDK_PIXBUF_MODULEDIR.
            stripped_env = {
                "PATH": "/usr/bin:/bin",
                "HOME": str(tmp_path),
                "XDG_DATA_DIRS": str(tmp_path / "no-such-xdg-data"),
                "XDG_DATA_HOME": str(tmp_path / "no-such-xdg-home"),
            }
            if comp.returncode == 0:
                for label, img, ew, eh in cases:
                    r = subprocess.run(
                        [str(ld_linux), "--library-path", str(lib_dir),
                         str(probe_bin), str(img), str(ew), str(eh)],
                        env=stripped_env, text=True, capture_output=True, check=False,
                    )
                    detail = (r.stdout.strip() or r.stderr.strip())
                    need(r.returncode == 0,
                         f"stripped env (no glycin/mime) {label} via bundled ld-linux: {detail}")

                # Also verify symlink-view relocation under the bundled loader.
                view_lib = tmp_path / "view" / "lib"
                view_lib.mkdir(parents=True)
                for entry in lib_dir.iterdir():
                    (view_lib / entry.name).symlink_to(entry)
                for label, img, ew, eh in cases[:2]:
                    r = subprocess.run(
                        [str(ld_linux), "--library-path", str(view_lib),
                         str(probe_bin), str(img), str(ew), str(eh)],
                        env=stripped_env, text=True, capture_output=True, check=False,
                    )
                    detail = (r.stdout.strip() or r.stderr.strip())
                    need(r.returncode == 0,
                         f"symlink-view relocation {label} via bundled ld-linux: {detail}")

                # Verify Backplane's hostlibs.rs mode (host /lib64/ld-linux-x86-64.so.2 with
                # glibc/GL/wayland/nss/gcc left out of <view>/lib) when host glibc >= bundled.
                # This directly exercises the dladdr()+realpath() relocation patch because
                # /proc/self/exe points to the host dynamic linker rather than the bundle.
                host_loader = Path(HOST_LOADER)
                h_glibc = host_glibc_minor()
                b_glibc = bundled_glibc_minor(lib_dir)
                if host_loader.is_file() and h_glibc is not None and b_glibc is not None and h_glibc >= b_glibc:
                    hostlibs_lib = tmp_path / "hostlibs-view" / "lib"
                    hostlibs_lib.mkdir(parents=True)
                    for entry in lib_dir.iterdir():
                        n = entry.name
                        if n in HOSTLIBS_LEFT_OUT_EXACT or n.startswith(("ld-linux", "libwayland-", "libnss_")):
                            continue
                        (hostlibs_lib / n).symlink_to(entry)
                    for label, img, ew, eh in cases[:2]:
                        r = subprocess.run(
                            [str(host_loader), "--library-path", str(hostlibs_lib),
                             str(probe_bin), str(img), str(ew), str(eh)],
                            env=stripped_env, text=True, capture_output=True, check=False,
                        )
                        detail = (r.stdout.strip() or r.stderr.strip())
                        need(r.returncode == 0,
                             f"hostlibs.rs view {label} via host ld-linux (glibc 2.{h_glibc}>=2.{b_glibc}): {detail}")
                else:
                    print(f"skip hostlibs.rs host-loader check (host glibc 2.{h_glibc}, bundled 2.{b_glibc})")

    if failures:
        print(f"PIXBUF_PACKAGE_FAILED {len(failures)}")
        sys.exit(1)
    print("PIXBUF_PACKAGE_OK")


if __name__ == "__main__":
    main()
