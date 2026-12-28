"""Frozen holdout comparison. Run from repository root with the embedding worker."""
import csv
import hashlib
import json
import re
import sqlite3
import sys
from ablation700 import DOCS, clauses, classify_extensions, read, worker
from benchmark_conditional import classify
from evaluate700 import metrics, prior_decision
from selective700 import eligible, selective_open

OUT = DOCS / "natural"


def key(text):
    return re.sub(r"[\W_]+", " ", text.casefold()).strip()


def dataset():
    old = json.loads((DOCS / "benchmark700/cases.json").read_text())
    seen = {key(r["text"]) for r in old}
    for name in ("intent_reverse.json", "intent_results.json"):
        for r in json.loads((DOCS / name).read_text()):
            seen.update(key(r.get(k, "")) for k in ("input", "output", "memory"))
    for line in (DOCS / "natural_eval/cases.tsv").read_text().splitlines():
        seen.add(key(line.split("\t")[-1]))
    cpp = (DOCS.parent / "tests/benchmark_intent.cpp").read_text()
    seen.update(map(key, re.findall(r'"([^"\n]+)"', cpp)))
    rows = []
    for d, block in enumerate((OUT / "dialogue.txt").read_text().strip().split("\n\n"), 1):
        for i, line in enumerate(block.splitlines()):
            labels, text = line.split("|")
            if key(text) in seen:
                raise ValueError(f"Overlap {d}.{i}")
            seen.add(key(text))
            rows.append(dict(id=f"D{d}.{i+1}", source="dialogue", text=text,
                             phase=("input", "output")[i % 2], label=labels.split()[0],
                             target=set(labels.split()) - {"other"}))
    archive = DOCS.parents[2] / "legacy/data/lam/memory/turn_stream.sqlite"
    db = sqlite3.connect(archive.resolve().as_uri() + "?immutable=1", uri=True)
    try:
        for i, role, text in db.execute(
                "SELECT turn_id,role,content FROM turn_stream WHERE turn_id BETWEEN 1 AND 68 ORDER BY turn_id"):
            if key(text) in seen:
                continue
            seen.add(key(text))
            rows.append(dict(id=f"A{i}", source="archive", text=text, label="other",
                             target=set(), phase="input" if role == "user" else "output"))
    finally:
        db.close()
    for r in rows:
        r["clean"] = re.sub(r"[*_`#]+", "", r["text"].casefold()).strip()
    return rows


def digest(text):
    return hashlib.sha256(text.encode()).hexdigest()


def collect(rows):
    texts = {r["clean"] for r in rows}
    texts.update(s for r in rows for s, topics in clauses(r) if topics or re.search("[a-z]", s))
    path = OUT / "scores.json"
    if len(sys.argv) > 1:
        with worker(sys.argv[1], "resolved") as embed:
            cache = {digest(t): embed(t) for t in sorted(texts)}
        path.write_text(json.dumps(cache, sort_keys=True, indent=1) + "\n")
    else:
        cache = json.loads(path.read_text())
    return {t: cache[digest(t)] for t in texts}


def decisions(r, scores, threshold):
    sim = scores[r["clean"]]
    r["confidence"] = max(sim.values())
    r["prior"] = prior_decision(r["text"], r["phase"],
                                {k: int(v*1e6) for k, v in sim.items()})["combined"]
    primary, pairs, _ = classify(r["text"], r["phase"], r["prior"], "resolved", scores.__getitem__)
    base = classify_extensions(r, scores, implicit=True)
    full = classify_extensions(r, scores, implicit=True, semantic=True)
    allowed = set(eligible(r))
    selective = classify_extensions(r, scores, implicit=True, semantic=True, allowed=allowed)

    def reject(pred):
        return (set(), "other") if r["confidence"] < threshold else pred

    return dict(conditional=(set(pairs.split()), primary), implicit=base,
                implicit_semantic=full, implicit_open_set=reject(base),
                implicit_semantic_open_set=reject(full), selective_semantic=selective,
                selective_open=selective_open(r, base, scores, threshold),
                selective_both=selective_open(r, selective, scores, threshold, allowed))


def save(name, records):
    with (OUT / name).open("w", newline="") as f:
        writer = csv.DictWriter(f, fieldnames=list(records[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(records)


def run():
    known = sorted(float(x["cosine"]) for x in read("benchmark700/combination_predictions.csv")
                   if x["method"] == "implicit" and x["label"] != "other")
    threshold = known[int(.05 * len(known))]
    rows = dataset()
    print(len(known), threshold, len(rows), flush=True)
    scores = collect(rows)
    records, summary = [], []
    for r in rows:
        r["pred"] = decisions(r, scores, threshold)
        for method, (pairs, primary) in r["pred"].items():
            records.append(dict(id=r["id"], phase=r["phase"], method=method, label=r["label"],
                                gold=" ".join(sorted(r["target"])), primary=primary,
                                pairs=" ".join(sorted(pairs)), confidence=r["confidence"], threshold=threshold))
    for source in ("dialogue", "archive"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if r["source"] == source and phase in ("all", r["phase"])]
            for method in rows[0]["pred"]:
                m = metrics(sub, [r["pred"][method] for r in sub])
                summary.append(dict(source=source, phase=phase, method=method,
                                    accuracy=m["primary"]/len(sub), **m))
    save("predictions.csv", records)
    save("summary.csv", summary)


if __name__ == "__main__":
    run()
