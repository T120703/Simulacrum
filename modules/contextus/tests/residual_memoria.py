"""Calibrate the residual on fallback proposals; keep natural routing unchanged."""
import json
import re
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

from memoria_scores import CACHE, CASES, worker
from strategy_ablation import (OUT, FROZEN, NEGATIVES, TOPICS, prepare, collect,
                               test_event, ARMS, BASE, metrics, dataset, read, write, key)
from native_natural import recognize

OLD = .010
FROZEN_RESIDUAL = OUT/"residual_threshold.json"


def negative_config(params, threshold):
    config = prepare(params)
    for engine in ("whole", "clauses"):
        for record in config[engine]["records"]:
            record["negative_examples"] = [NEGATIVES[record["key"]]]
        config[engine]["gates"][-1]["scoring"]["threshold"] = threshold
    return config


def calibrate(binary, params, path):
    rows = json.loads(CASES.read_text())
    assert len(rows) == 700
    path.write_text(json.dumps(negative_config(params, 0.0)))
    candidates, routed, linked = [], 0, 0
    with worker(binary, path) as native:
        for i, (row, evidence) in enumerate(zip(rows, map(json.loads, CACHE.read_text().splitlines()), strict=True)):
            assert row["id"] == evidence["id"]
            text = re.sub(r"[*_`#]+", "", row["text"].casefold()).strip()
            row.update(clean=text, target=set(row["pairs"]), whole=[evidence["whole"]],clauses=evidence["units"])
            if (row["origin"]=="legacy_llm" and rows[i-1]["origin"]=="legacy_user"
                    and rows[i-1]["source"]==row["source"]):
                linked += 1
            else:
                memory = {}
            # Reuse positive retrieval, but run native decisions and negative scoring.
            def call(engine, utterance, state):
                if engine in ("whole","clauses"):
                    return row[engine]
                return native(engine, utterance, state)
            pred, confidence = recognize(call,row,memory,("selective_both","dialogue_state"))
            row["base"] = pred["dialogue_state"]
            if row["base"][0]:
                continue
            whole = evidence["whole"]
            scores = sorted((max(whole.get("ask_"+t,0),whole.get("give_"+t,0)) for t in TOPICS),reverse=True)
            cues = {k:"1" for k in (*TOPICS,"ask","block") if k in whole}
            hits, = native("classify_route",text,dict(cues,primary="other",best=str(confidence),
                                                       gap=str(scores[0]-scores[1])))
            pairs = pred["selective_both"][0]
            if "uncertain" in hits:
                routed += 1
                if pairs:
                    raise ValueError("Direct calibration is possible; revisit proxy protocol")
            if not pairs:
                continue
            raw, = native("whole",text,{})
            for p in sorted(pairs):
                candidates.append(dict(id=row["id"],pair=p,correct=int(p in row["target"]),
                                       residual=raw.get(p,0.0)))
    assert linked==32 and candidates
    write("residual_candidates.csv",candidates)
    # Fixed 0.001 grid. Choose F1 on proposed pairs, then fewer FP and minimum change.
    grid = []
    for i in range(1001):
        threshold = i/1000
        kept = [c for c in candidates if c["residual"] > 0 and c["residual"] >= threshold]
        tp = sum(c["correct"] for c in kept)
        fp,fn = len(kept)-tp, sum(c["correct"] for c in candidates)-tp
        grid.append(dict(threshold=threshold,tp=tp,fp=fp,fn=fn,micro_f1=2*tp/(2*tp+fp+fn)))
    chosen = max(grid,key=lambda g:(g["micro_f1"],-g["fp"],-abs(g["threshold"]-OLD)))
    write("residual_grid.csv",grid)
    actual = metrics(rows,[r["base"] for r in rows])
    frozen = dict(n=len(rows),routed=routed,original_proposals=0,original_metrics_at_all_thresholds=actual,
                  proxy="Dialogue State other and nonempty Selective Both, no uncertainty gate",
                  original=grid[10],selected=chosen)
    FROZEN_RESIDUAL.write_text(json.dumps(frozen,indent=2)+"\n")
    print(frozen,flush=True)


def evaluate(binary,params,path):
    frozen = json.loads(FROZEN_RESIDUAL.read_text())
    threshold = frozen["selected"]["threshold"]
    rows = dataset()
    assert not {key(r["text"]) for r in json.loads(CASES.read_text())} & {key(r["text"]) for r in rows}
    path.write_text(json.dumps(prepare(params)))
    collect(binary,path,rows,params)
    refs = {(r["id"],r["method"]):r for r in read("natural/native/strategy_predictions.csv")}
    records, summary = [], []
    for name, cutoff in (("negative",OLD),("negative_proxy",threshold)):
        path.write_text(json.dumps(negative_config(params,cutoff)))
        with worker(binary,path) as native:
            for row in rows:
                if not row["history"] or row["source"]=="archive":
                    memories = {m:{} for m in ARMS}
                    for h in row["history"]:
                        test_event(native,h,memories,params)
                test_event(native,row,memories,params)
                for m in ARMS:
                    if m=="negative" and name!="negative":
                        continue
                    ref = refs[row["id"],m]
                    assert row["pred"][m] == (set(ref["pairs"].split()),ref["primary"])
                    assert int(ref["routed"]) == row["trace"][m]["routed"]
                pairs,primary = row["pred"]["negative"]
                row["pred"][name+"_saved"] = pairs,primary
                records.append(dict(id=row["id"],method=name,threshold=cutoff,phase=row["phase"],
                                    label=row["label"],gold=" ".join(sorted(row["target"])),primary=primary,
                                    pairs=" ".join(sorted(pairs)),**row["trace"]["negative"]))
    for source in ("combined","dialogue","archive"):
        for phase in ("all","input","output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for m in (*BASE,"domain","context","negative","negative_proxy"):
                k = m+"_saved" if m.startswith("negative") else m
                scores = metrics(sub,[r["pred"][k] for r in sub])
                summary.append(dict(source=source,phase=phase,method=m,accuracy=scores["primary"]/len(sub),**scores))
    write("residual_predictions.csv",records)
    write("residual_summary.csv",summary)


if __name__=="__main__":
    params = json.loads(FROZEN.read_text())["parameters"]
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"config.json"
        calibrate(sys.argv[1],params,path)
        evaluate(sys.argv[1],params,path)
