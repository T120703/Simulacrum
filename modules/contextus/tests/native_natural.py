"""Replay native definitions against the same utterances and ordered histories."""
import csv
import json
import subprocess
import sys
from context_natural import histories
from natural import dataset, metrics, read
from native_config import OUT, TOPICS, EXAMPLES, configs

METHODS = ("implicit_open_set", "selective_both", "dialogue_state")


def write(name, rows):
    with (OUT/name).open("w", newline="") as out:
        writer = csv.DictWriter(out, fieldnames=list(rows[0]), lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def arguments(hit, phase, confidence):
    # The native state supports scalar comparisons, but cannot compute a
    # cross-topic gap. Export ranking features, never gold annotations.
    state = {k: "1" for k in hit if k not in EXAMPLES}
    state.update(phase=phase, **{"global": str(confidence)})
    if "ask" in hit or "statement" in hit:
        state["strong"] = "1"
    if hit.keys() & EXAMPLES.keys():
        scores = {}
        for t in TOPICS:
            a, g = hit.get("ask_"+t, 0), hit.get("give_"+t, 0)
            scores[t] = max(a, g)
            state["evidence."+t] = str(scores[t])
            state["larger."+t] = "ask" if a > g else "give"
        explicit = set(TOPICS) & hit.keys()
        if len(explicit) == 1:
            state["single"] = "1"
        if not explicit:
            first, second = sorted(scores, key=scores.get, reverse=True)[:2]
            state.update(winner=first, best=str(scores[first]), gap=str(scores[first]-scores[second]))
    return state


def recognize(call, row, memory, methods=METHODS, *, combination=None):
    if combination not in (None, "state_only", "state_fallback"):
        raise ValueError(combination)
    text, phase = row["clean"], row["phase"]
    whole, = call("whole", text, {})
    confidence = max(whole.get(k, 0) for k in EXAMPLES)
    mentioned = set(TOPICS) & whole.keys()
    units = call("clauses", text, {} if mentioned else {"no_topic": "1"})
    states = [arguments(unit, phase, confidence) for unit in units]
    results = {}
    for name in methods:
        mode = "selective" if name == "selective_both" or combination else "dialogue"
        pairs = set()
        for state in states:
            hits, = call(mode, text, state)
            pairs.update(k.split(".")[1] for k in hits
                         if k.startswith(("direct.", "rescue.", "explicit.", "generated.", "local.")))
        # Keep selective fallback first. Optionally try the dialogue fallback on empty output.
        best = max(EXAMPLES, key=lambda k: whole.get(k, 0))
        if not pairs:
            ranking = sorted((max(whole.get("ask_"+t, 0), whole.get("give_"+t, 0))
                              for t in TOPICS), reverse=True)
            modes = (mode, "dialogue") if combination == "state_fallback" else (mode,)
            for resolver in modes:
                fallback, = call(resolver, text, {"fallback": best, "global": str(confidence),
                                                 "topic_gap": str(ranking[0]-ranking[1])})
                pairs.update(k.split(".")[1] for k in fallback if k.startswith("fallback."))
                if pairs:
                    break
        primary = max(sorted(pairs), key=lambda k: whole.get(k, 0), default="other")
        if name == "dialogue_state":
            state = {k: "1" for k in ("ask", "block", "confirm") if k in whole}
            for t in TOPICS:
                if not mentioned or mentioned == {t}:
                    state["compatible."+t] = "1"
            state.update(memory)
            changes, = call("dialogue", text, state)
            for prefix in ("confirm.", "answer."):
                choice = [k.split(".")[1] for k in changes if k.startswith(prefix)]
                if choice:
                    primary, = choice
                    pairs = {primary}
                    break
        results[name] = pairs, primary
    if "dialogue_state" in results:
        update_memory(memory, results["dialogue_state"][0])
    return results, confidence


def update_memory(memory, pairs):
    pending = {p[4:] for p in pairs if p.startswith("ask_")}
    focus = {p.split("_")[1] for p in pairs}
    memory.pop("pending", None)
    if len(pending) == 1:
        memory["pending"] = next(iter(pending))
    if focus:
        memory.pop("focus", None)
        if len(focus) == 1:
            memory["focus"] = next(iter(focus))


def evaluate(call, rows, memoria=False):
    reference = "natural/native/predictions.csv" if memoria else "natural/context_predictions.csv"
    prefix = "inmemory_" if memoria else "python_"
    refs = {(x["id"], x["method"]): x for x in read(reference)}
    old_scores = {x["id"]: float(x["confidence"]) for x in read("natural/predictions.csv")}
    records, summary = [], []
    for r, h in zip(rows, histories(rows), strict=True):
        if not h or r["source"] == "archive":
            memory = {}
            if h:
                recognize(call, h[0], memory)
        r["pred"], confidence = recognize(call, r, memory)
        if not memoria and abs(confidence-old_scores[r["id"]]) > 1e-4:
            raise ValueError(f"Embedding drift {r['id']} {confidence} vs {old_scores[r['id']]}")
        for method in METHODS:
            ref = refs[r["id"], method]
            assert (r["target"], r["label"], h[0]["id"] if h else "") == (
                set(ref["gold"].split()), ref["label"], ref["previous"])
            r["pred"][prefix+method] = set(ref["pairs"].split()), ref["primary"]
            pairs, primary = r["pred"][method]
            records.append(dict(id=r["id"], previous=ref["previous"], phase=r["phase"], method=method,
                                label=r["label"], gold=ref["gold"], primary=primary,
                                pairs=" ".join(sorted(pairs)), previous_primary=ref["primary"],
                                previous_pairs=ref["pairs"], confidence=confidence))
    for source in ("combined", "dialogue", "archive"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if source in ("combined", r["source"]) and phase in ("all", r["phase"])]
            for method in rows[0]["pred"]:
                m = metrics(sub, [r["pred"][method] for r in sub])
                summary.append(dict(source=source, phase=phase, method=method, accuracy=m["primary"]/len(sub), **m))
    if memoria:
        if not any(r["confidence"] > 0 for r in records):
            raise ValueError("Memoria returned no semantic evidence")
        for r in records:
            r["inmemory_confidence"] = refs[r["id"],r["method"]]["confidence"]
    return records, summary


if __name__ == "__main__":
    path = OUT/"definitions.json"
    assert json.loads(path.read_text()) == configs()
    if len(sys.argv) not in (2, 3) or sys.argv[2:] not in ([], ["memoria"]):
        raise SystemExit("usage: native_natural.py BINARY [memoria]")
    memoria = len(sys.argv) == 3
    with subprocess.Popen([sys.argv[1], path, *sys.argv[2:]], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, bufsize=1) as proc:
        def call(engine, text, state):
            print(json.dumps(dict(engine=engine, text=text, state=state)), file=proc.stdin, flush=True)
            return json.loads(proc.stdout.readline())
        try:
            records, summary = evaluate(call, dataset(), memoria)
        finally:
            proc.stdin.close()
        if proc.wait():
            raise RuntimeError("Worker failed")
    prefix = "memoria_" if memoria else ""
    write(prefix+"predictions.csv", records)
    write(prefix+"summary.csv", summary)
