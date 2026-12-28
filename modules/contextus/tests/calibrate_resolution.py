"""Grouped leave-one-input-out threshold calibration on frozen clause scores."""
import csv
import json
from collections import Counter, defaultdict
from itertools import product

from benchmark_conditional import classify, resolve
from score_clauses import mixed, read, DOCS

FIXED = (70, 2)
GRID = sorted(product(range(60, 91), range(1, 16)),
              key=lambda p: ((p[0]-70)**2 + (p[1]-2)**2, p))
GROUPS = {"global": ["all"], "act": ["ask", "give"],
          "topic": ["code", "time", "place", "lead"]}


def load():
    texts = {str(x["case"]): x for name in ("intent_results", "intent_reverse")
             for x in json.loads((DOCS / (name + ".json")).read_text())}
    scores = {}
    with (DOCS / "clause_scores.jsonl").open() as f:
        for line in f:
            x = json.loads(line)
            scores[x["case"], x["phase"], x["index"]] = x
    prior = {(r["case"], r["group"]): r for r in read("intent_clauses.csv")}
    rows = []
    for row in read("resolution/resolved-1.csv"):
        if row["mode"] != "resolved":
            continue
        case, group = row["case"], row["group"]
        phase = "input" if group == "input" else "output"
        row["fold"] = texts[case]["input"]
        row["target"] = set(row["gold"].split())
        row["prior"] = prior[case, group]["previous_primary"]
        entries = iter(scores[case, phase, int(i)] for i in row["indices"].split())
        decisions = []

        def lookup(span):
            entry = next(entries)
            if entry["text"] != span:
                raise ValueError("Clause mismatch")
            return entry["scores"]

        def capture(values, linguistic, candidate):
            decisions.append((values, linguistic, candidate))
            return resolve(values, linguistic, candidate)

        primary, pairs, indices = classify(texts[case][phase], phase, row["prior"],
                                           "resolved", lookup, resolver=capture)
        if (primary != row["primary"] or pairs != row["pairs"] or
                indices != list(map(int, row["indices"].split()))):
            raise ValueError("Live reference mismatch")
        row["decisions"] = decisions
        # Recover the pairs contributed by spans that bypassed embedding.
        row["static"] = set()
        if indices:
            def omit(*args):
                return "_omit"
            entries = iter(scores[case, phase, i] for i in indices)
            _, static, _ = classify(texts[case][phase], phase, row["prior"],
                                     "resolved", lookup, resolver=omit)
            row["static"] = set(static.split()) - {"_omit"}
        else:
            row["static"] = set(pairs.split())
        rows.append(row)
    if len(rows) != 80 or len({r["fold"] for r in rows}) != 32:
        raise ValueError("Incomplete evaluation")
    return rows


def bucket(mode, candidate):
    act, topic = candidate.split("_")
    return {"global": "all", "act": act, "topic": topic}[mode]


def predict(row, mode, params):
    pairs = row["static"].copy()
    for values, linguistic, candidate in row["decisions"]:
        t, m = params.get(bucket(mode, candidate), FIXED)
        pairs.add(resolve(values, linguistic, candidate, t/100, m/100))
    primary = row["prior"]
    if len(pairs) == 1 and primary != "other":
        primary = next(iter(pairs))
    return pairs, primary


def fit(rows, mode):
    # With one direction of disagreement per topic, pair errors are additive.
    # Refuse independent fitting if opposing overrides can interact.
    totals = {}
    by_fold = defaultdict(Counter)
    for name in GROUPS[mode]:
        for p in GRID:
            loss = 0
            for r in rows:
                if r["group"] == "scripted":
                    continue
                pred, _ = predict(r, mode, {name: p})
                err = len(pred ^ r["target"])
                loss += err
                by_fold[r["fold"]][name, p] += err
            totals[name, p] = loss
    return {fold: {name: min(GRID, key=lambda p: totals[name, p]-by_fold[fold][name, p])
                   for name in GROUPS[mode]} for fold in [*sorted(by_fold), None]}


def run():
    rows = load()
    directions = defaultdict(set)
    counts = Counter()
    for r in rows:
        for _, a, b in r["decisions"]:
            if a != b and r["group"] != "scripted":
                directions[b.split("_")[1]].add(b.split("_")[0])
                counts[b] += 1
    if any(len(s) > 1 for s in directions.values()):
        raise ValueError("Joint search required for opposing overrides")
    print("Disagreements", counts)
    fits = {m: fit(rows, m) for m in GROUPS}
    for m, fit_map in fits.items():
        print(m, "full fit", fit_map[None], "fold counts",
              Counter(str(v) for k, v in fit_map.items() if k is not None))
    for r in rows:
        r["pred"] = {"fixed": predict(r, "global", {})}
        if r["pred"]["fixed"] != (set(r["pairs"].split()), r["primary"]):
            raise ValueError("Reconstructed pairs differ")
        for mode in GROUPS:
            r["pred"][mode] = predict(r, mode, fits[mode][r["fold"]])
            r["pred"][mode+"_fit"] = predict(r, mode, fits[mode][None])
    with (DOCS / "resolution/calibration.csv").open("w") as f:
        out = csv.writer(f, lineterminator="\n")
        out.writerow(["case","group","label","gold","mode","primary","pairs","thresholds_percent"])
        for r in rows:
            for mode, (pairs, primary) in r["pred"].items():
                params = fits[mode.split("_")[0]][None if mode.endswith("_fit") else r["fold"]] if mode != "fixed" else {"all": FIXED}
                out.writerow([r["case"], r["group"], r["label"], r["gold"], mode, primary,
                              " ".join(sorted(pairs)), json.dumps(params, sort_keys=True)])
    for mode in rows[0]["pred"]:
        for group in ("main", "output", "scripted"):
            tp = fp = fn = primary = exact = mtp = mfp = 0
            for r in rows:
                if not (r["group"] == group or group == "main" and r["group"] != "scripted"):
                    continue
                pred, label = r["pred"][mode]
                gold = r["target"]
                tp += len(pred & gold)
                fp += len(pred - gold)
                fn += len(gold - pred)
                exact += pred == gold
                primary += label == r["label"]
                mtp += mixed(pred) and mixed(gold)
                mfp += mixed(pred) and not mixed(gold)
            print(mode, group, primary, exact, tp, fp, fn, mtp, mfp)


if __name__ == "__main__":
    run()
