"""Score frozen ordinary and reverse-role turns. See docs/ARCHITECTURE.md."""
import csv
import json
from pathlib import Path
import sys

docs = Path(__file__).resolve().parents[1] / "docs"
results = Path(sys.argv[1])
writer = csv.writer(sys.stdout, lineterminator="\n")
writer.writerow(["dataset", "case", "phase", "label", "baseline", "soft", "combo", "scores"])
for dataset in ("intent_results", "intent_reverse"):
    rows = json.loads((docs / (dataset + ".json")).read_text())
    runs = {}
    for mode in ("baseline", "combo-input", "combo-output"):
        path = results / (dataset + "-" + mode)
        runs[mode] = [json.loads(line) for line in path.read_text().splitlines()]
        if [r["case"] for r in runs[mode]] != [r["case"] for r in rows]:
            raise ValueError(f"Missing or reordered cases in {path}")
    for i, row in enumerate(rows):
        base = runs["baseline"][i]
        for phase, key in (("input", "expected"), ("output", "output_label")):
            group = row.get("group", "original")
            if phase == "input" and group in ("guided", "scripted"):
                continue  # Same eight user statements as reverse.
            if group != "scripted" and base[phase] != row[phase + "_prediction"]:
                raise ValueError(f"Baseline drift on case {row['case']} {phase}")
            writer.writerow([group, row["case"], phase, row[key], base[phase],
                             base["soft_" + phase], runs["combo-" + phase][i][phase],
                             json.dumps(base.get(phase + "_scores", {}), sort_keys=True)])
