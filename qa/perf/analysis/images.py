#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Compare independent high-quality renders with both random and fixed-stream references."""
import argparse
import itertools
import json
import math
from pathlib import Path

import numpy as np
from PIL import Image
from scipy.ndimage import gaussian_filter


def compare(a, b, peak):
    if a.shape != b.shape or not (np.isfinite(a).all() and np.isfinite(b).all()):
        raise ValueError("nonfinite or different image dimensions")
    delta = (a - b)[..., :3]
    rms = np.sqrt(np.mean(delta**2, dtype=np.float64))

    def blur(array):
        return gaussian_filter(array, 1.5, radius=5)

    # SSIM with 11x11 Gaussian windows, population variance and valid centers.
    weights = np.array([.2126, .7152, .0722])
    x, y = (im[..., :3] @ weights for im in (a, b))
    c1, c2 = (.01*peak)**2, (.03*peak)**2
    mx, my = blur(x), blur(y)
    vx, vy = blur(x*x)-mx*mx, blur(y*y)-my*my
    cov = blur(x*y)-mx*my
    ssim = (2*mx*my+c1)*(2*cov+c2)/((mx*mx+my*my+c1)*(vx+vy+c2))
    return dict(mae=float(np.mean(np.abs(delta), dtype=np.float64)), rms=float(rms),
                psnr_db=20*math.log10(peak/rms) if rms else None,
                ssim=float(ssim[5:-5, 5:-5].mean()),
                alpha_changed=int(np.count_nonzero(a[..., 3] != b[..., 3])),
                pixels_changed=int(np.any(a != b, axis=2).sum()))


def read_png(path):
    with Image.open(path) as image:
        if image.size != (1568, 872):
            raise ValueError("unexpected dimensions")
        return np.array(image.convert("RGBA"), dtype=np.float32)


def pngs(root, board):
    paths = sorted((root / board / "render").glob("[cw]*[0-9]/output/render.png"))
    if len(paths) != 6:
        raise ValueError(f"expected six trials in {root / board}")
    return paths


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("root", type=Path)
    ap.add_argument("run")
    ap.add_argument("--captures", nargs=2, default=["scalar", "current"])
    args = ap.parse_args()
    results = {}
    dest = args.root / args.run
    for board in ["jetson", "miner", "hubble"]:
        after = pngs(dest, board)
        frames = [read_png(p) for p in pngs(args.root / "baseline", board)]
        radiance = [args.root / ("radiance-" + kind) / board / "render/timer"
                    for kind in ["reference", *args.captures]]
        ref, scalar, current = radiance
        if len({p.read_bytes() for p in after + [p / "output/render.png" for p in (scalar, current)]}) != 1:
            raise ValueError(f"{board} PNGs differ between trials or scalar and optimized code")
        if (scalar / "linear.f32").read_bytes() != (current / "linear.f32").read_bytes():
            raise ValueError(f"{board} optimized linear color differs from seeded scalar")
        linear = [np.fromfile(p / "linear.f32", dtype=np.float32).reshape(872, 1568, 4)
                  for p in (ref, current)]
        image = read_png(after[0])
        results[board] = dict(linear_vs_original=compare(*linear, 1),
                              png_vs_original=[compare(image, old, 255) for old in frames],
                              original_pairs=[compare(a, b, 255) for a, b in itertools.combinations(frames, 2)])
        print(board, results[board]["linear_vs_original"], flush=True)
    (dest / "images.json").write_text(json.dumps(results, indent=2, allow_nan=False))


if __name__ == "__main__":
    main()
