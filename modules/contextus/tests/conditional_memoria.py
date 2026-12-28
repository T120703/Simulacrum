"""Select a fallback through native Consilium triggers with frozen Memoria scores."""
import json
import sys
from tempfile import TemporaryDirectory
from pathlib import Path
from calibrate_memoria import FROZEN, METHODS, definitions
from combine_memoria import VARIANTS, step
from context_natural import histories
from memoria_scores import worker
from native_config import OUT, TOPICS, cond, gate, pack, rule
from native_natural import recognize, update_memory, write
from natural import dataset, metrics, read

NAME = "conditional"
BASE = (*METHODS, *VARIANTS)


def selector():
    evidence = rule("evidence", *(cond(k) for k in (*TOPICS, "ask")), match="any")
    route = rule("use_selective", cond("primary", "eq", "other"), cond("block", "not_exists"),
                 cond("evidence", "active", source="intent"))
    return dict(schema_version=1, packs=[pack("check", [evidence]), pack("route", [route])],
                gates=[gate(0, "check"), gate(1, "route")])


def event(native, row, memories, *, compare=step):
    cache = {}

    def call(engine, text, state):
        if engine not in ("whole", "clauses"):
            return native(engine, text, state)
        key = (engine, text, tuple(sorted(state.items())))
        if key not in cache:
            cache[key] = native(engine, text, state)
        return cache[key]

    text = row["clean"]
    # Stage state changes until the final decision is known.
    state = memories[NAME]
    first, confidence = recognize(call, row, state.copy(), ("dialogue_state",))
    result = first["dialogue_state"]
    whole, = call("whole", text, {})
    cues = {k: "1" for k in (*TOPICS, "ask", "block") if k in whole}
    hits, = call("selector", text, dict(cues, primary=result[1]))
    routed = "use_selective" in hits
    assert routed == (not result[0] and "block" not in cues and bool(cues))
    if routed:
        fallback, _ = recognize(call, row, {}, ("selective_both",))
        result = fallback["selective_both"]
    update_memory(state, result[0])
    # Independent comparator runs use only the shared retrieval evidence.
    predictions, score = compare(call, row, memories)
    assert score == confidence
    predictions[NAME] = result
    return predictions, dict(routed=int(routed), before=first["dialogue_state"][1],
                             cues=" ".join(sorted(cues)), confidence=confidence)


def run(binary):
    config = json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    assert config == definitions(json.loads(FROZEN.read_text())["parameters"])
    config["selector"] = selector()
    refs = {(x["id"],x["method"]): x for x in read("natural/native/memoria_combined_predictions.csv")}
    rows = dataset()
    assert len(rows) == 81 and len(refs) == 324
    records, summary = [], []
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"definitions.json"
        path.write_text(json.dumps(config))
        with worker(binary, path) as native:
            for row, history in zip(rows, histories(rows), strict=True):
                if not history or row["source"] == "archive":
                    memories = {k: {} for k in ("baseline", *VARIANTS, NAME)}
                    if history:
                        event(native, history[0], memories)
                pred, trace = event(native, row, memories)
                row.update(pred=pred, trace=trace)
                for method, (pairs, primary) in pred.items():
                    entry = dict(id=row["id"], previous=history[0]["id"] if history else "",
                                 phase=row["phase"], method=method, label=row["label"],
                                 gold=" ".join(sorted(row["target"])), primary=primary,
                                 pairs=" ".join(sorted(pairs)))
                    if method in BASE:
                        ref = refs[row["id"], method]
                        if any(ref[k]!=v for k,v in entry.items()) or abs(trace["confidence"]-float(ref["confidence"]))>1e-4:
                            raise ValueError(f"Baseline drift {method} {row['id']}")
                    else:
                        records.append(dict(entry, **trace))
    for source in ("combined", "dialogue", "archive"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for method in (*BASE, NAME):
                m = metrics(sub, [r["pred"][method] for r in sub])
                summary.append(dict(source=source, phase=phase, method=method, accuracy=m["primary"]/len(sub), **m))
    (OUT/"selector.json").write_text(json.dumps(config["selector"], indent=2)+"\n")
    write("conditional_predictions.csv", records)
    write("conditional_summary.csv", summary)


if __name__ == "__main__":
    run(sys.argv[1])
