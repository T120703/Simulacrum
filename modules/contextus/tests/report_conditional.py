"""Summarize timed clause policies with controls separated from primary accuracy."""
import csv
import math
import statistics
import sys
from score_clauses import mixed

with open(sys.argv[1]) as source:
    rows = list(csv.DictReader(source))

for mode in ("rules", "conditional", "eligible", "full", "hybrid"):
    batch = [r for r in rows if r["mode"] == mode]
    if len(batch) != 80 or len({(r["case"], r["group"]) for r in batch}) != 80:
        raise ValueError("Invalid set of cases for " + mode)
    for group in ("input", "output", "scripted", "main", "all"):
        subset = [r for r in batch if group == r["group"] or group == "all"
                  or (group == "main" and r["group"] != "scripted")]
        tp = fp = fn = primary = exact = mixed_fp = mixed_tp = 0
        for row in subset:
            gold, pred = set(row["gold"].split()), set(row["pairs"].split())
            tp += len(pred & gold)
            fp += len(pred - gold)
            fn += len(gold - pred)
            primary += row["primary"] == row["label"]
            exact += gold == pred
            mixed_fp += mixed(pred) and not mixed(gold)
            mixed_tp += mixed(pred) and mixed(gold)
        ms = sorted(float(r["ms"]) for r in subset)
        calls = sum(int(r["calls"]) for r in subset)
        print(mode, group, "primary/exact", primary, exact, "TP/FP/FN", tp, fp, fn,
              "F1", round(2*tp/(2*tp+fp+fn), 5), "mixed TP/FP", mixed_tp, mixed_fp,
              "calls", calls, "ms total/mean/p50/p95",
              *(round(v, 3) for v in (sum(ms), statistics.mean(ms), statistics.median(ms),
                                      ms[math.ceil(.95*len(ms))-1])))
