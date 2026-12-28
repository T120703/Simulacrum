"""Grid search on 700 cases only. Verify replay against the native rule engine."""
from itertools import product
import json
import sys
from memoria_scores import CACHE, CASES, worker
from native_config import OUT, EXAMPLES, TOPICS, THRESHOLD, configs, decisions
from native_natural import arguments, recognize, write
from evaluate700 import metrics

METHODS = ("selective_both", "dialogue_state")
BASE = {METHODS[0]: (THRESHOLD, .02, .70), METHODS[1]: (THRESHOLD, 0., .70)}
FROZEN = OUT/"memoria_calibration.json"


def prepare(r, raw, previous):
    assert r["id"] == raw["id"]
    r.update(target=set(r["pairs"]), clean=r["text"], raw=raw)
    r["linked"] = (r["origin"] == "legacy_llm" and previous["origin"] == "legacy_user"
                   and previous["source"] == r["source"])
    whole = raw["whole"]
    r["best"] = max(EXAMPLES, key=lambda k: whole.get(k, 0))
    scores = sorted((max(whole.get("ask_"+t, 0), whole.get("give_"+t, 0)) for t in TOPICS), reverse=True)
    r["conf"], r["gap"] = scores[0], scores[0]-scores[1]
    r["mentioned"] = set(TOPICS) & whole.keys()
    r["direct"], r["generated"] = [], []
    for hit in raw["units"]:
        state = arguments(hit, r["phase"], scores[0])
        for t in TOPICS:
            if "larger."+t not in state:
                continue
            act = "ask" if "ask" in hit else "give" if "statement" in hit else state["larger."+t]
            pair = act+"_"+t
            if t in hit:
                rescue = "single" in state and "strong" in state
                r["direct"].append((pair, float(state["evidence."+t]), rescue))
            if state.get("winner") == t:
                r["generated"].append((pair, float(state["best"]), float(state["gap"])))


def replay(rows, method, params):
    threshold, margin, candidate = params
    dialogue = method == METHODS[1]
    out = []
    for r in rows:
        passed = r["conf"] >= threshold
        whole = r["raw"]["whole"]
        pairs = {k for k, score, strong in r["direct"]
                 if passed or (not dialogue and (strong or score >= threshold))}
        if not dialogue:
            pairs.update(k for k, score, gap in r["generated"]
                         if gap >= margin and (score >= threshold or (passed and score >= candidate)))
        if not pairs and passed and (not dialogue or r["gap"] >= margin):
            pairs.add(r["best"])
        # The only linked histories in cases.json are one prompt and its response.
        if dialogue and r["linked"] and "ask" not in whole and "block" not in whole:
            prev = out[-1][0]
            focus = {k.split("_")[1] for k in prev}
            pending = {k[4:] for k in prev if k.startswith("ask_")}
            for topics in ([focus, pending] if "confirm" in whole else [pending]):
                if len(topics) == 1 and not r["mentioned"] - topics:
                    pairs = {"give_"+next(iter(topics))}
                    break
        out.append((pairs, max(sorted(pairs), key=lambda k: whole.get(k, 0), default="other")))
    return out


def search(rows, method):
    original = BASE[method]
    thresholds = [i/200 for i in range(120,171)] + [THRESHOLD]
    margins = [i/200 for i in range(17)]
    candidates = [i/100 for i in range(64,81,2)] if method == METHODS[0] else [.70]
    best = None
    count = 0
    gold = sum(len(r["target"]) for r in rows)
    profile = []
    for params in product(thresholds, margins, candidates):
        pred = replay(rows, method, params)
        tp = fp = correct = 0
        for r, (pairs, label) in zip(rows, pred, strict=True):
            tp += len(pairs & r["target"])
            fp += len(pairs - r["target"])
            correct += label == r["label"]
        distance = sum(abs(a-b) for a,b in zip(params, original))
        rank = (2*tp/(tp+fp+gold), -fp, correct, -distance)
        profile.append((params, rank))
        if best is None or rank > best[0]:
            best = rank, params
        count += 1
    # Record the best calibration result at each margin, including zero.
    frontier = []
    for margin in margins:
        param, score = max((item for item in profile if item[0][1] == margin), key=lambda x:x[1])
        frontier.append(dict(method=method, margin=margin, threshold=param[0],
                             candidate=param[2] if method == METHODS[0] else "",
                             micro_f1=score[0], fp=-score[1], primary=score[2]))
    return dict(zip(("threshold","margin","candidate"),best[1])), count, frontier


def definitions(params):
    config = configs()
    for mode, method in zip(("selective","dialogue"), METHODS):
        config[mode] = decisions(mode, **params[method])
    return config


def verify(binary, path, rows, setting, params):
    # Feed exact native evidence back to the real decision gates for parity.
    expected = {m: replay(rows, m, params[m]) for m in METHODS}
    with worker(binary, path) as native:
        for i, r in enumerate(rows):
            if not r["linked"]:
                memory = {}
            def call(engine, text, state):
                if engine == "whole":
                    return [r["raw"]["whole"]]
                if engine == "clauses":
                    return r["raw"]["units"]
                return native(engine, text, state)
            pred, _ = recognize(call, r, memory, METHODS)
            for method in METHODS:
                if pred[method] != expected[method][i]:
                    raise ValueError((setting, r["id"], method, pred[method], expected[method][i]))
    return [dict(setting=setting, method=m, **metrics(rows, expected[m])) for m in METHODS]


def run(binary):
    rows = json.loads(CASES.read_text())
    for i,(r, raw) in enumerate(zip(rows,map(json.loads,CACHE.read_text().splitlines()),strict=True)):
        prepare(r, raw, rows[i-1])
    assert len(rows)==700 and sum(r["linked"] for r in rows)==32
    params, counts, profile = {}, {}, []
    for m in METHODS:
        params[m], counts[m], frontier = search(rows, m)
        profile.extend(frontier)
    params[METHODS[1]].pop("candidate")
    path = OUT/"memoria_calibrated_definitions.json"
    path.write_text(json.dumps(definitions(params), indent=1, ensure_ascii=False)+"\n")
    summary = verify(binary, OUT/"definitions.json", rows, "original", BASE)
    tuned = {m:(p["threshold"],p["margin"],p.get("candidate",.70)) for m,p in params.items()}
    summary.extend(verify(binary, path, rows, "calibrated", tuned))
    write("memoria_calibration_summary.csv", summary)
    write("memoria_margin_profile.csv", profile)
    FROZEN.write_text(json.dumps(dict(parameters=params, combinations=counts),indent=2)+"\n")
    print(FROZEN.read_text())


if __name__ == "__main__":
    run(sys.argv[1])
