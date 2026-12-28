"""Selective extensions of implicit recognition, with frozen reference checks."""
import json
import re
import sys
from ablation700 import (OUT, NEED, TOPICS, cache, clauses, classify_extensions, metrics,
                         prepare, read, save, speech_act, worker)

EXTRA = OUT / "selective_scores.jsonl"


def eligible(row):
    parts = list(clauses(row))
    has_topic = any(topics for _, topics in parts)
    for span, topics in parts:
        if topics or not re.search("[a-z]", span):
            continue
        cue = speech_act(span, row["phase"], 0)[0]
        if not has_topic or NEED.search(span) or cue in ("question", "request", "interrogative"):
            yield span


def selective_open(row, prediction, scores, threshold, allowed=()):
    pairs, primary = prediction
    if row["confidence"] >= threshold:
        return prediction
    kept = set()
    for span, topics in clauses(row):
        if not topics:
            if span not in allowed:
                continue
            ranking = sorted(((max(scores[span][a+t] for a in ("ask_", "give_")), t)
                              for t in TOPICS), reverse=True)
            if ranking[0][0] < 0.70 or ranking[0][0] - ranking[1][0] < 0.02:
                continue
            topics = {ranking[0][1]}
        for pair in pairs:
            topic = pair.split("_")[1]
            if topic not in topics:
                continue
            evidence = max(scores[span][a + topic] for a in ("ask_", "give_"))
            cue = speech_act(span, row["phase"], 0)[0]
            explicit = (len(topics) == 1 and
                        ((pair.startswith("ask_") and (cue in ("question","request","interrogative")
                                                      or NEED.search(span)))
                         or (pair.startswith("give_") and cue == "statement")))
            if evidence >= threshold or explicit:
                kept.add(pair)
    if primary in kept:
        return kept, primary
    return kept, next(iter(kept)) if len(kept) == 1 else "other"


def run():
    rows, scores = prepare(), cache()
    refs = {(int(x["id"]), x["method"]): x for x in read("benchmark700/combination_predictions.csv")}
    thresholds = {}
    for r in rows:
        text = re.sub(r"[*_`#]+", "", r["text"].casefold()).strip()
        r["confidence"] = max(scores[text].values())
    for f in range(6):
        known = sorted(r["confidence"] for r in rows if r["fold"] != f and r["label"] != "other")
        thresholds[f] = known[int(.05*len(known))]
    if EXTRA.exists():
        for line in EXTRA.read_text().splitlines():
            item = json.loads(line)
            scores[item["text"]] = item["scores"]
    missing = sorted({span for r in rows if r["confidence"] < thresholds[r["fold"]]
                      for span, topics in clauses(r) if topics and span not in scores})
    if missing:
        with worker(sys.argv[1], "resolved") as embed, EXTRA.open("a") as out:
            for text in missing:
                scores[text] = embed(text)
                print(json.dumps(dict(text=text, scores=scores[text]), ensure_ascii=False), file=out)
    records, summary = [], []
    for r in rows:
        threshold = thresholds[r["fold"]]
        base = classify_extensions(r, scores, implicit=True)
        full = classify_extensions(r, scores, implicit=True, semantic=True)
        def reject(pred):
            return (set(), "other") if r["confidence"] < threshold else pred
        pred = dict(implicit=base, implicit_semantic=full, implicit_open_set=reject(base),
                    implicit_semantic_open_set=reject(full))
        for method, (pairs, primary) in pred.items():
            old = refs[r["id"], method]
            if (primary != old["primary"] or pairs != set(old["pairs"].split())
                    or threshold != float(old["threshold"])):
                raise ValueError(f"Reference drift {r['id']} {method}")
        allowed = set(eligible(r))
        selective = classify_extensions(r, scores, implicit=True, semantic=True, allowed=allowed)
        pred.update(selective_semantic=selective, selective_open=selective_open(r, base, scores, threshold),
                    selective_both=selective_open(r, selective, scores, threshold, allowed))
        r["pred"] = pred
        for name, (pairs, primary) in pred.items():
            records.append(dict(id=r["id"],fold=r["fold"],category=r["category"], phase=r["phase"],
                                method=name,label=r["label"],primary=primary,gold=" ".join(r["pairs"]),
                                pairs=" ".join(sorted(pairs)),confidence=r["confidence"],threshold=threshold))
    for group in ["all","input","output","legacy","new"] + sorted({r["category"] for r in rows}):
        sub = [r for r in rows if group in ("all",r["phase"],r["category"],
                                            "legacy" if r["fold"] == 0 else "new")]
        for name in rows[0]["pred"]:
            results = [r["pred"][name] for r in sub]
            stats = metrics(sub, results)
            other = [(r["label"]=="other", primary=="other") for r,(_,primary) in zip(sub,results)]
            stats.update(unknown_tp=sum(a and b for a,b in other),unknown_fp=sum(not a and b for a,b in other),
                         unknown_fn=sum(a and not b for a,b in other))
            summary.append(dict(group=group,method=name,**stats))
            if group in ("all","legacy"):
                print(group,name,*stats.values())
    save("selective_predictions.csv",records)
    save("selective_metrics.csv",summary)


if __name__ == "__main__":
    run()
