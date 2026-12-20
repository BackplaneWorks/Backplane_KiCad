#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Build and install a self-contained, glycin-free gdk-pixbuf + librsvg SVG loader
# for the Backplane KiCad Linux runtime bundle.
#
# Ubuntu 26.04's system libgdk_pixbuf-2.0.so.0 is compiled with -Dglycin=enabled
# and no built-in PNG/JPEG/GIF/TIFF loaders, so bundling it without Glycin loaders
# causes GTK3 to SIGABRT on icon loads on Ubuntu 22.04/24.04 and other hosts without
# matching Glycin 2 loaders (Backplane#2070, Backplane_KiCad#31).
#
# Building gdk-pixbuf 2.44.5 (same ABI/SONAME as Ubuntu 26.04) with:
#   -Dglycin=disabled -Dbuiltin_loaders=all -Drelocatable=true
# plus bundling librsvg2-common's classic libpixbufloader_svg.so eliminates the
# Glycin / bubblewrap / host-glibc dependency completely.
#
# Usage:
#   scripts/backplane-linux-gdk-pixbuf.sh build   <work_dir>   <prefix_dir>
#   scripts/backplane-linux-gdk-pixbuf.sh install <prefix_dir> <runtime_root> <copied_tsv>

set -euo pipefail

GDK_PIXBUF_VERSION="2.44.5"
GDK_PIXBUF_URL="https://download.gnome.org/sources/gdk-pixbuf/2.44/gdk-pixbuf-${GDK_PIXBUF_VERSION}.tar.xz"
GDK_PIXBUF_SHA256="69b93e09139b80c0ee661503d60deb5a5874a31772b5184b9cd5462a4100ab68"
GDK_PIXBUF_BINARY_VERSION="2.10.0"

patch_gdk_pixbuf_io() {
  local io_c="$1"
  python3 - "$io_c" <<'PY'
import sys
from pathlib import Path

path = Path(sys.argv[1])
src = path.read_text(encoding="utf-8")

# 1. Define _GNU_SOURCE before system headers and include <dlfcn.h>/<limits.h> on Linux
#    so gdk_pixbuf_get_toplevel() can locate libgdk_pixbuf-2.0.so.0 via dladdr().
old_head = '#include "config.h"\n'
new_head = (
    '#if defined(__linux__) && !defined(_GNU_SOURCE)\n'
    '#define _GNU_SOURCE\n'
    '#endif\n'
    '#include "config.h"\n'
)
assert src.count(old_head) == 1, "expected unique #include \"config.h\" in gdk-pixbuf-io.c"
src = src.replace(old_head, new_head, 1)

old_darwin = (
    '#ifdef OS_DARWIN\n'
    '#include <mach-o/dyld.h>\n'
    '#endif\n'
)
new_darwin = (
    '#ifdef OS_DARWIN\n'
    '#include <mach-o/dyld.h>\n'
    '#endif\n'
    '#ifdef OS_LINUX\n'
    '#include <dlfcn.h>\n'
    '#include <limits.h>\n'
    '#endif\n'
)
assert src.count(old_darwin) == 1, "expected unique OS_DARWIN include block in gdk-pixbuf-io.c"
src = src.replace(old_darwin, new_darwin, 1)

# 2. On Linux, resolve bundle root from libgdk_pixbuf-2.0.so.0 via dladdr() + realpath()
#    instead of /proc/self/exe.  When launched via ld-linux-x86-64.so.2 --library-path,
#    /proc/self/exe points at the dynamic linker (possibly /lib64/ld-linux-x86-64.so.2
#    under Backplane's hostlibs view), whereas dladdr() + realpath() always resolves
#    to <runtime_root>/lib/libgdk_pixbuf-2.0.so.0.
old_linux_toplevel = """#elif defined (OS_LINUX)
    gchar *exe_path, *bin_dir;

    exe_path = g_file_read_link ("/proc/self/exe", NULL);
    bin_dir = g_dirname(exe_path);
    toplevel = g_build_path (G_DIR_SEPARATOR_S, bin_dir, "..", NULL);
    g_free (exe_path);
    g_free (bin_dir);
"""
new_linux_toplevel = """#elif defined (OS_LINUX)
    Dl_info info;
    if (dladdr ((const void *) gdk_pixbuf_get_toplevel, &info) &&
        info.dli_fname != NULL && info.dli_fname[0] != '\\0') {
      char resolved[PATH_MAX];
      const char *lib_path = realpath (info.dli_fname, resolved) ? resolved : info.dli_fname;
      gchar *lib_dir = g_path_get_dirname (lib_path);
      toplevel = g_path_get_dirname (lib_dir);
      g_free (lib_dir);
    } else {
      gchar *exe_path, *bin_dir;

      exe_path = g_file_read_link ("/proc/self/exe", NULL);
      bin_dir = g_dirname(exe_path);
      toplevel = g_build_path (G_DIR_SEPARATOR_S, bin_dir, "..", NULL);
      g_free (exe_path);
      g_free (bin_dir);
    }
"""
assert src.count(old_linux_toplevel) == 1, "expected unique OS_LINUX toplevel block in gdk-pixbuf-io.c"
src = src.replace(old_linux_toplevel, new_linux_toplevel, 1)

# 3. When GIO MIME sniffing finds no match (e.g., stripped XDG_DATA_DIRS or a minimal
#    host/container without shared-mime-info), fall back to gdk-pixbuf's built-in
#    magic-byte signature matcher so PNG/JPEG/SVG/etc. still decode cleanly.
old_mime_end = """        g_free (mime_type);
#else
        gint score, best = 0;

        for (modules = get_file_formats (); modules; modules = g_slist_next (modules)) {
                GdkPixbufModule *module = (GdkPixbufModule *)modules->data;

                if (module->info->disabled)
                        continue;

                score = format_check (module, buffer, size);
                if (score > best) {
                        best = score; 
                        selected = module;
                }
                if (score >= 100) 
                        break;
        }
#endif"""
new_mime_end = """        g_free (mime_type);
#endif
        if (selected == NULL) {
                gint score, best = 0;

                for (modules = get_file_formats (); modules; modules = g_slist_next (modules)) {
                        GdkPixbufModule *module = (GdkPixbufModule *)modules->data;

                        if (module->info->disabled)
                                continue;

                        score = format_check (module, buffer, size);
                        if (score > best) {
                                best = score;
                                selected = module;
                        }
                        if (score >= 100)
                                break;
                }
        }"""
assert src.count(old_mime_end) == 1, "expected unique GDK_PIXBUF_USE_GIO_MIME fallback block in gdk-pixbuf-io.c"
src = src.replace(old_mime_end, new_mime_end, 1)

path.write_text(src, encoding="utf-8")
PY
}

cmd_build() {
  local work_dir="$1"
  local prefix_dir="$2"
  mkdir -p "$work_dir" "$prefix_dir"
  work_dir="$(cd "$work_dir" && pwd)"
  prefix_dir="$(cd "$prefix_dir" && pwd)"

  local tarball="${work_dir}/gdk-pixbuf-${GDK_PIXBUF_VERSION}.tar.xz"
  if [ ! -f "$tarball" ]; then
    curl -sSfL --retry 5 --retry-delay 10 --retry-all-errors -o "${tarball}.part" "$GDK_PIXBUF_URL"
    mv "${tarball}.part" "$tarball"
  fi
  echo "${GDK_PIXBUF_SHA256}  ${tarball}" | sha256sum -c -

  local src_dir="${work_dir}/gdk-pixbuf-${GDK_PIXBUF_VERSION}"
  local build_dir="${work_dir}/build"
  rm -rf "$src_dir" "$build_dir"
  tar -C "$work_dir" -xf "$tarball"

  cp "${src_dir}/gdk-pixbuf/gdk-pixbuf-io.c" "${work_dir}/gdk-pixbuf-io.c.orig"
  patch_gdk_pixbuf_io "${src_dir}/gdk-pixbuf/gdk-pixbuf-io.c"
  diff -u --label a/gdk-pixbuf/gdk-pixbuf-io.c --label b/gdk-pixbuf/gdk-pixbuf-io.c \
    "${work_dir}/gdk-pixbuf-io.c.orig" "${src_dir}/gdk-pixbuf/gdk-pixbuf-io.c" \
    > "${work_dir}/gdk-pixbuf-io.c.patch" || test "$?" -eq 1
  test -s "${work_dir}/gdk-pixbuf-io.c.patch"

  meson setup "$build_dir" "$src_dir" \
    --prefix=/ \
    --libdir=lib \
    -Dbuildtype=release \
    -Dglycin=disabled \
    -Dpng=enabled \
    -Djpeg=enabled \
    -Dtiff=enabled \
    -Dgif=enabled \
    -Dothers=enabled \
    -Dbuiltin_loaders=all \
    -Drelocatable=true \
    -Dgio_sniffing=true \
    -Dintrospection=disabled \
    -Ddocumentation=false \
    -Dgtk_doc=false \
    -Dman=false \
    -Dtests=false \
    -Dinstalled_tests=false \
    -Dthumbnailer=disabled

  ninja -C "$build_dir"
  rm -rf "$prefix_dir"
  DESTDIR="$prefix_dir" meson install -C "$build_dir" --no-rebuild

  local lib="${prefix_dir}/lib/libgdk_pixbuf-2.0.so.0"
  test -f "$lib"
  local dyn
  dyn="$(readelf -d "$lib")"
  if printf '%s\n' "$dyn" | grep -qi 'libglycin'; then
    echo "ERROR: built libgdk_pixbuf-2.0.so.0 still references libglycin" >&2
    exit 1
  fi

  local lic_dir="${prefix_dir}/share/gdk-pixbuf-license"
  mkdir -p "$lic_dir"
  cp "${src_dir}/COPYING" "${lic_dir}/COPYING"
  cp "${work_dir}/gdk-pixbuf-io.c.patch" "${lic_dir}/gdk-pixbuf-io.c.patch"
  cat > "${lic_dir}/metadata.txt" <<META
Package: gdk-pixbuf
Version: ${GDK_PIXBUF_VERSION}
License: LGPL-2.1-or-later
Source-URL: ${GDK_PIXBUF_URL}
Source-SHA256: ${GDK_PIXBUF_SHA256}
Patches: gdk-pixbuf-io.c.patch (generated by scripts/backplane-linux-gdk-pixbuf.sh in the matching -source.tar.gz)
Build-Options: -Dglycin=disabled -Dpng=enabled -Djpeg=enabled -Dtiff=enabled -Dgif=enabled -Dothers=enabled -Dbuiltin_loaders=all -Drelocatable=true -Dgio_sniffing=true
META
}

cmd_install() {
  local prefix_dir="$1"
  local runtime_root="$2"
  local copied_tsv="$3"
  prefix_dir="$(cd "$prefix_dir" && pwd)"
  runtime_root="$(cd "$runtime_root" && pwd)"

  local built_lib="${prefix_dir}/lib/libgdk_pixbuf-2.0.so.0"
  local query_bin="${prefix_dir}/bin/gdk-pixbuf-query-loaders"
  # the build's own multiarch directory (x86_64-linux-gnu, aarch64-linux-gnu): the system's librsvg SVG loader
  local multiarch
  multiarch="${MULTIARCH:-$(gcc -print-multiarch)}"
  local svg_src="/usr/lib/${multiarch}/gdk-pixbuf-2.0/${GDK_PIXBUF_BINARY_VERSION}/loaders/libpixbufloader_svg.so"
  test -f "$built_lib"
  test -x "$query_bin"
  test -f "$svg_src"

  mkdir -p "${runtime_root}/lib" \
           "${runtime_root}/lib/gdk-pixbuf-2.0/${GDK_PIXBUF_BINARY_VERSION}/loaders" \
           "${runtime_root}/licenses/source/gdk-pixbuf"

  cp -L "$built_lib" "${runtime_root}/lib/libgdk_pixbuf-2.0.so.0"
  cp "${prefix_dir}/share/gdk-pixbuf-license/COPYING" "${runtime_root}/licenses/source/gdk-pixbuf/COPYING"
  cp "${prefix_dir}/share/gdk-pixbuf-license/gdk-pixbuf-io.c.patch" "${runtime_root}/licenses/source/gdk-pixbuf/gdk-pixbuf-io.c.patch"
  cp "${prefix_dir}/share/gdk-pixbuf-license/metadata.txt" "${runtime_root}/licenses/source/gdk-pixbuf/metadata.txt"
  printf 'libgdk_pixbuf-2.0.so.0\tsource:gdk-pixbuf\n' >> "$copied_tsv"

  local svg_rel="lib/gdk-pixbuf-2.0/${GDK_PIXBUF_BINARY_VERSION}/loaders/libpixbufloader_svg.so"
  local svg_dst="${runtime_root}/${svg_rel}"
  cp -L "$svg_src" "$svg_dst"
  printf 'libpixbufloader_svg.so\t%s\n' "$svg_src" >> "$copied_tsv"

  local cache_file="${runtime_root}/lib/gdk-pixbuf-2.0/${GDK_PIXBUF_BINARY_VERSION}/loaders.cache"
  LD_LIBRARY_PATH="${prefix_dir}/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" \
    "$query_bin" "$svg_dst" \
    | python3 -c '
import sys
svg_rel = sys.argv[1]
svg_suffix = "/libpixbufloader_svg.so\""
out = []
for line in sys.stdin:
    if line.startswith("# LoaderDir ="):
        continue
    if line.startswith("\"") and line.rstrip().endswith(svg_suffix):
        out.append(f"\"{svg_rel}\"\n")
    else:
        out.append(line)
text = "".join(out)
assert f"\"{svg_rel}\"" in text, f"missing {svg_rel} in loaders.cache"
assert "\"svg\"" in text, "missing svg format entry in loaders.cache"
for line in text.splitlines():
    if line.startswith("\"/"):
        raise SystemExit(f"absolute path leaked into loaders.cache: {line}")
sys.stdout.write(text)
' "$svg_rel" > "$cache_file"
}

case "${1:-}" in
  build)
    [ "$#" -eq 3 ] || { echo "usage: $0 build <work_dir> <prefix_dir>" >&2; exit 2; }
    cmd_build "$2" "$3"
    ;;
  install)
    [ "$#" -eq 4 ] || { echo "usage: $0 install <prefix_dir> <runtime_root> <copied_tsv>" >&2; exit 2; }
    cmd_install "$2" "$3" "$4"
    ;;
  *)
    echo "usage: $0 {build <work_dir> <prefix_dir>|install <prefix_dir> <runtime_root> <copied_tsv>}" >&2
    exit 2
    ;;
esac
