"""Single and combined extensions of the frozen conditional clause benchmark."""
import json
import re
import sys
from benchmark_conditional import worker, NO_ANSWER, TOPICS, EXTRA, BOUNDARY, speech_act
from evaluate700 import OUT, prepare, predict, metrics, save
from score_clauses import DOCS, read

EXTRA_FILE = OUT / "candidate_scores.jsonl"


def clauses(row):
    clean = re.sub(r"[*_`#]+", "", row["text"].casefold()).strip()
    for span in BOUNDARY.split(clean):
        if not span.strip() or (row["phase"] == "output" and NO_ANSWER.search(span)):
            continue
        topics = {t for t in TOPICS if re.search(TOPICS[t], span) or re.search(EXTRA[t], span)}
        yield span, topics


def cache():
    scores = {}
    for path in (DOCS / "clause_scores.jsonl", OUT / "scores.jsonl", EXTRA_FILE):
        if path.exists():
            with path.open() as f:
                for line in f:
                    data = json.loads(line)
                    scores[data["text"]] = data["scores"]
    return scores


def collect(rows, binary):
    scores = cache()
    needed = sorted({s for r in rows for s, topics in clauses(r)
                     if not topics and re.search(r"[a-z]", s)} - scores.keys())
    print(len(needed), "additional clauses", flush=True)
    if needed:
        with worker(binary, "resolved") as embed, EXTRA_FILE.open("a") as out:
            for s in needed:
                print(json.dumps(dict(text=s, scores=embed(s)), ensure_ascii=False), file=out, flush=True)


# Need, missing information, expectation or indirect request. No project names.
NEED = re.compile(
    r"\b(?:perlu|butuh|membutuhkan|memerlukan|menunggu|mengharapkan|penasaran|"
    r"ingin tahu|ingin mengetahui|belum (?:saya |aku |kami )?(?:tahu|punya|menerima|mendapat|jelas)|"
    r"masih mencari|lupa|mohon|kabari|tolong|bisa bantu)\b")


def classify_extensions(row, scores, *, semantic=False, implicit=False, allowed=None):
    from benchmark_conditional import QUESTIONS, STATEMENT
    pairs = set()
    request = None
    for span, topics in clauses(row):
        generated = not topics
        if generated:
            if not semantic or (allowed is not None and span not in allowed) or not re.search(r"[a-z]", span):
                continue
            sim = scores[span]
            ranking = sorted(((max(sim["ask_"+t], sim["give_"+t]), t) for t in TOPICS), reverse=True)
            (best, topic), (second, _) = ranking[:2]
            if best < 0.70 or best - second < 0.02:
                continue
            topics = {topic}
        cue, prefix, _ = speech_act(span, row["phase"], 0)
        if implicit and NEED.search(span) and "?" not in span:
            pairs.update("ask_" + t for t in topics)
            if len(topics) == 1:
                request = "ask_" + next(iter(topics))
        elif cue == "fallback" or (not generated and STATEMENT.search(span) and
                                  ("?" in span or QUESTIONS.search(span))):
            for t in topics:
                pairs.add(max(("ask_"+t, "give_"+t), key=scores[span].get))
        else:
            pairs.update(prefix+t for t in topics)
    prior = row["prior"]
    if not pairs and prior != "other":
        pairs.add(prior)
    if request:
        return pairs, request
    return pairs, next(iter(pairs)) if len(pairs) == 1 and prior != "other" else prior


def semantic(row, scores):
    return classify_extensions(row, scores, semantic=True)


def implicit(row, scores):
    return classify_extensions(row, scores, implicit=True)


def evaluate():
    rows = prepare()
    scores = cache()
    baseline = {int(r["id"]): r for r in read("benchmark700/predictions.csv")
                if r["method"] == "conditional"}
    for r in rows:
        r["confidence"] = max(scores[re.sub(r"[*_`#]+", "", r["text"].casefold()).strip()].values())
    thresholds = {}
    for f in range(6):
        known = sorted(r["confidence"] for r in rows if r["fold"] != f and r["label"] != "other")
        thresholds[f] = known[int(len(known)*0.05)]
    print("5th percentiles", thresholds)
    references = {(int(x["id"]), x["method"]): x for x in read("benchmark700/ablation_predictions.csv")}
    if len(references) != 2800:
        raise ValueError("Incomplete single-method reference")
    out, summary = [], []
    for r in rows:
        base = predict(r, "global", {"all": (-100,-100)})
        ref = baseline[r["id"]]
        if base != (set(ref["pairs"].split()), ref["primary"]):
            raise ValueError("Baseline drift")
        threshold = thresholds[r["fold"]]
        r["pred"] = dict(conditional=base, semantic=semantic(r, scores),
                         implicit=implicit(r, scores),
                         open_set=(set(),"other") if r["confidence"] < threshold else base)
        for name, (pairs, primary) in r["pred"].items():
            old = references[r["id"], name]
            if (pairs != set(old["pairs"].split()) or primary != old["primary"]
                    or threshold != float(old["threshold"])):
                raise ValueError(f"Reference mismatch for {name} on {r['id']}")
        r["pred"]["implicit_semantic"] = classify_extensions(r, scores, implicit=True, semantic=True)
        for name in ("implicit", "semantic", "implicit_semantic"):
            r["pred"][name+"_open_set"] = ((set(), "other") if r["confidence"] < threshold
                                          else r["pred"][name])
        for name, (pairs, primary) in r["pred"].items():
            out.append(dict(id=r["id"], fold=r["fold"], category=r["category"], phase=r["phase"],
                            method=name, label=r["label"], primary=primary, gold=" ".join(r["pairs"]),
                            pairs=" ".join(sorted(pairs)), cosine=r["confidence"], threshold=threshold))
    for group in ["all","input","output","legacy","new"] + sorted({r["category"] for r in rows}):
        sub = [r for r in rows if group in ("all",r["phase"],r["category"],
                                             "legacy" if r["fold"] == 0 else "new")]
        for mode in rows[0]["pred"]:
            results = [r["pred"][mode] for r in sub]
            stats = metrics(sub,results)
            other = [(r["label"]=="other", primary=="other") for r,(_,primary) in zip(sub,results)]
            stats.update(unknown_tp=sum(a and b for a,b in other),
                         unknown_fp=sum(not a and b for a,b in other),
                         unknown_fn=sum(a and not b for a,b in other),
                         topic_hits=sum(len({p.split("_")[1] for p in r["target"]} &
                                            {p.split("_")[1] for p in pairs}) for r,(pairs,_) in zip(sub,results)),
                         topic_total=sum(len({p.split("_")[1] for p in r["target"]}) for r in sub))
            summary.append(dict(group=group,method=mode,**stats))
            if group in ("all","implicit","explicit","legacy"):
                print(group, mode, *stats.values())
    save("combination_predictions.csv",out)
    save("combination_metrics.csv",summary)


if __name__ == "__main__":
    if len(sys.argv) > 1:
        collect(prepare(), sys.argv[1])
    evaluate()
