"""Validate repeated live trials and summarize accuracy once per distinct case."""
import csv
import math
import statistics
import sys
from score_clauses import mixed, read

def key(r):
    return r["case"], r["group"]

reference = {key(r): r for r in read("intent_conditional.csv") if r["mode"] == "conditional"}
trials = []
for path in sys.argv[1:]:
    with open(path) as f:
        rows = list(csv.DictReader(f))
    if len(rows) != 160:
        raise ValueError("Expected two complete modes per trial")
    trials.append(rows)

if not trials:
    raise ValueError("Supply trial CSV files")
for mode in ("conditional", "resolved"):
    runs = [{key(r): r for r in trial if r["mode"] == mode} for trial in trials]
    for run in runs:
        if run.keys() != reference.keys() or len(run) != 80:
            raise ValueError("Case mismatch")
        for k, r in run.items():
            for field in ("label", "gold", "indices", "calls", "pairs", "primary"):
                expected = runs[0][k] if mode == "resolved" and field in ("pairs", "primary") else reference[k]
                if r[field] != expected[field]:
                    raise ValueError(f"Drift: {mode} {k} {field}")
    for group in ("main", "output", "scripted", "all"):
        subset = [r for r in runs[0].values() if group == "all" or r["group"] == group
                  or (group == "main" and r["group"] != "scripted")]
        tp = fp = fn = primary = exact = mtp = mfp = mfn = 0
        for row in subset:
            gold, pred = set(row["gold"].split()), set(row["pairs"].split())
            tp += len(pred & gold)
            fp += len(pred - gold)
            fn += len(gold - pred)
            primary += row["primary"] == row["label"]
            exact += gold == pred
            mtp += mixed(pred) and mixed(gold)
            mfp += mixed(pred) and not mixed(gold)
            mfn += not mixed(pred) and mixed(gold)
        timings = [[float(run[key(r)]["ms"]) for r in subset] for run in runs]
        ms = sorted(v for batch in timings for v in batch)
        print(mode, group, "N/primary/exact", len(subset), primary, exact, "TP/FP/FN", tp, fp, fn,
              "P/R/F1", *(round(x, 5) for x in (tp/(tp+fp), tp/(tp+fn), 2*tp/(2*tp+fp+fn))),
              "mixed TP/FP/FN", mtp, mfp, mfn, "calls", sum(int(r["calls"]) for r in subset),
              "mean/p95", round(statistics.mean(ms), 3), round(ms[math.ceil(.95*len(ms))-1], 3),
              "trial seconds", [round(sum(t)/1000, 3) for t in timings])
