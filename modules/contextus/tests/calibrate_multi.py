"""Joint threshold search with a training-fold mixed-act recall constraint."""
import csv
import json
from collections import Counter
from itertools import product

from calibrate_resolution import FIXED, GRID, GROUPS, bucket, fit, load, predict, resolve
from score_clauses import DOCS, mixed, read


def choices(rows, mode, name):
    # Equivalent decisions on the frozen score grid have identical predictions.
    # GRID starts with the closest setting to the previous default.
    events = [(s, a, b) for r in rows if r["group"] != "scripted"
              for s, a, b in r["decisions"] if a != b and bucket(mode, b) == name]
    seen = set()
    for t, m in GRID:
        signature = tuple(resolve(s, a, b, t/100, m/100) for s, a, b in events)
        if signature not in seen:
            seen.add(signature)
            yield t, m


def metrics(rows, outputs):
    tp = fp = fn = hit = false = miss = correct = exact = 0
    for r, (pairs, primary) in zip(rows, outputs, strict=True):
        gold = r["target"]
        tp += len(pairs & gold)
        fp += len(pairs - gold)
        fn += len(gold - pairs)
        hit += mixed(pairs) and mixed(gold)
        false += mixed(pairs) and not mixed(gold)
        miss += mixed(gold) and not mixed(pairs)
        correct += primary == r["label"]
        exact += pairs == gold
    return dict(n=len(rows), primary=correct, exact=exact, tp=tp, fp=fp, fn=fn,
                precision=tp/(tp+fp), recall=tp/(tp+fn), micro_f1=2*tp/(2*tp+fp+fn),
                mixed_tp=hit, mixed_fp=false, mixed_fn=miss)


def calibrate(rows, mode):
    names = GROUPS[mode]
    fits = {}
    for held in [None, *sorted({r["fold"] for r in rows})]:
        idx = [i for i, r in enumerate(rows) if r["group"] != "scripted" and r["fold"] != held]
        train = [rows[i] for i in idx]
        ranked = []
        options = [list(choices(train, mode, name)) for name in names]
        for settings in product(*options):
            params = dict(zip(names, settings))
            distance = sum((t-FIXED[0])**2 + (m-FIXED[1])**2 for t, m in settings)
            result = metrics(train, [predict(r, mode, params) for r in train])
            if result["mixed_fn"] == 0:
                ranked.append((-result["micro_f1"], result["fp"], result["mixed_fp"], distance, settings))
        if not ranked:
            raise ValueError("No setting maintains training recall")
        fits[held] = dict(zip(names, min(ranked)[-1]))
    print(mode, "full", fits[None],
          "folds", Counter(str(v) for k, v in fits.items() if k is not None))
    return fits


def run():
    rows = load()
    reference = {(r["case"], r["group"]): r for r in read("resolution/calibration.csv")
                 if r["mode"] == "global"}
    previous = fit(rows, "global")
    policies = {m: calibrate(rows, m) for m in GROUPS}
    predictions, summary = [], []
    for name in ("fixed", "previous", *policies):
        for full in ([False, True] if name in policies else [False]):
            mode = name if name in policies else "global"
            results = []
            for row in rows:
                fold = None if full else row["fold"]
                params = ({"all": FIXED} if name == "fixed" else
                          previous[fold] if name == "previous" else policies[name][fold])
                pairs, primary = predict(row, mode, params)
                if name == "previous":
                    old = reference[row["case"], row["group"]]
                    if pairs != set(old["pairs"].split()) or primary != old["primary"]:
                        raise ValueError("Previous calibration mismatch")
                results.append((pairs, primary))
                predictions.append(dict(mode=name, full_fit=full, case=row["case"], group=row["group"],
                                        label=row["label"], gold=row["gold"], primary=primary,
                                        pairs=" ".join(sorted(pairs)), settings_percent=json.dumps(params)))
            for group in ("main", "input", "output", "scripted"):
                idx = [i for i,r in enumerate(rows) if r["group"] == group or
                       (group == "main" and r["group"] != "scripted")]
                stats = metrics([rows[i] for i in idx], [results[i] for i in idx])
                summary.append(dict(mode=name, full_fit=full, group=group, **stats))
                if group in ("main", "output"):
                    print(name, full, group, *stats.values())
    for filename, records in (("multi_objective", predictions), ("multi_metrics", summary)):
        with (DOCS / "resolution" / (filename + ".csv")).open("w") as f:
            writer = csv.DictWriter(f, fieldnames=list(records[0]), lineterminator="\n")
            writer.writeheader()
            writer.writerows(records)


if __name__ == "__main__":
    run()
