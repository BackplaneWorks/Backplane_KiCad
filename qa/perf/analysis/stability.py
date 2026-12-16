#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Quantify variations without assigning tolerances or dropping failed moves."""
import argparse
import itertools
import json
from pathlib import Path

from PIL import Image, ImageChops


def measured(path):
    records = sorted(path.glob("[cw]*[0-9]/result.json"))
    if len(records) != 6:
        raise ValueError(f"expected six trials for {path}")
    return [p.parent for p in records]


def frames(path):
    images = []
    for trial in measured(path):
        with Image.open(trial / "output/render.png") as image:
            images.append(image.convert("RGBA"))
    variations = []
    for a, b in itertools.combinations(images, 2):
        diff = ImageChops.difference(a, b)
        r, g, b, alpha = diff.split()
        delta = ImageChops.lighter(ImageChops.lighter(r, g), ImageChops.lighter(b, alpha))
        variations.append(a.width*a.height - delta.histogram()[0])
    return dict(pairs=len(variations), pixels=a.width*a.height,
                min_changed_pixels=min(variations), max_changed_pixels=max(variations))


def routes(path):
    events = []
    outcomes = []
    schedules = set()
    for trial in measured(path):
        rec = json.loads((trial / "result.json").read_bytes())
        lines = (trial / "output/data.txt").read_text().splitlines()
        schedules.add(tuple(line for line in lines if line.startswith("job ")))
        moves = [line.split() for line in lines if line[:1].isdigit()]
        if len(moves) != rec["moves"] or int(moves[-1][3]) != rec["assertions"]:
            raise ValueError(f"bad trace {trial}")
        # Compare outcome and traces separately from cumulative assertion counts.
        events.append([tuple(row[:2] + row[4:]) for row in moves])
        outcomes.append(dict(trial=rec["trial"], assertions=rec["assertions"],
                             start_failures=lines.count("start failed"), **rec["counts"]))
    if len(schedules) != 1 or len({tuple(row[0] for row in trial) for trial in events}) != 1:
        raise ValueError(f"different move schedules at {path}")
    changed = [i for i, results in enumerate(zip(*events), 1) if len(set(results)) > 1]
    return dict(trials=outcomes, variable_moves=changed)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run", type=Path)
    run = ap.parse_args().run
    data = {}
    for board in ("jetson", "miner", "hubble"):
        data[board] = dict(render=frames(run / board / "render"))
        for mode in ("shove", "walkaround"):
            data[board][mode] = routes(run / board / mode)
    (run / "stability.json").write_text(json.dumps(data, indent=2) + "\n")


if __name__ == "__main__":
    main()
