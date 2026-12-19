"""Compare saved Contextus replay predictions against the original annotations."""
import csv
import json
import sys
from pathlib import Path

dataset, directory = map(Path, sys.argv[1:])
rows = json.loads(dataset.read_text())
ids = [row["case"] for row in rows]
if len(set(ids)) != len(ids):
    raise ValueError("Duplicate case ID")

runs = {}
for mode in ("baseline", "input", "output", "contrast"):
    path = directory / ("phase-" + mode)
    predictions = [json.loads(line) for line in path.read_text().splitlines()]
    if [r["case"] for r in predictions] != ids:
        raise ValueError(f"Case mismatch in {mode}")
    runs[mode] = predictions

writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["case", "phase", "label", "baseline", "phase_aware", "contrast"])
for i, row in enumerate(rows):
    for phase, label in (("input", "expected"), ("output", "output_label")):
        base = runs["baseline"][i][phase]
        if base != row[phase + "_prediction"]:
            print(f"Baseline drift on case {ids[i]} {phase}", file=sys.stderr)
        writer.writerow([ids[i], phase, row[label], base,
                         runs[phase][i][phase], runs["contrast"][i][phase]])
