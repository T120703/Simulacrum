"""Frozen native Selective Both followed by state resolution, with separate histories."""
import json
import sys
from calibrate_memoria import FROZEN, METHODS, definitions
from context_natural import histories
from memoria_scores import worker
from native_config import OUT
from native_natural import recognize, write
from natural import dataset, metrics, read

VARIANTS = ("state_only", "state_fallback")


def step(native, row, memories):
    # One shared retrieval per event. State-dependent gates always run independently.
    cache = {}

    def call(engine, text, state):
        if engine not in ("whole", "clauses"):
            return native(engine, text, state)
        key = (engine, text, tuple(sorted(state.items())))
        if key not in cache:
            cache[key] = native(engine, text, state)
        return cache[key]

    pred, confidence = recognize(call, row, memories["baseline"], METHODS)
    for variant in VARIANTS:
        result, _ = recognize(call, row, memories[variant], ("dialogue_state",), combination=variant)
        pred[variant] = result["dialogue_state"]
    return pred, confidence


def run(binary):
    path = OUT/"memoria_calibrated_definitions.json"
    assert json.loads(path.read_text()) == definitions(json.loads(FROZEN.read_text())["parameters"])
    refs = {(r["id"], r["method"]): r for r in read("natural/native/memoria_calibrated_predictions.csv")}
    rows = dataset()
    assert len(rows) == 81 and len(refs) == 162
    records, summary = [], []
    with worker(binary, path) as native:
        for row, history in zip(rows, histories(rows), strict=True):
            if not history or row["source"] == "archive":
                memories = {name: {} for name in ("baseline", *VARIANTS)}
                if history:
                    step(native, history[0], memories)
            previous = history[0]["id"] if history else ""
            pred, confidence = step(native, row, memories)
            for method, (pairs, primary) in pred.items():
                entry = dict(id=row["id"], previous=previous, phase=row["phase"], method=method,
                             label=row["label"], gold=" ".join(sorted(row["target"])),
                             primary=primary, pairs=" ".join(sorted(pairs)))
                if method in METHODS:
                    ref = refs[row["id"], method]
                    if any(ref[k] != v for k,v in entry.items()) or abs(confidence-float(ref["confidence"])) > 1e-4:
                        raise ValueError(f"Baseline drift {method} {row['id']}")
                records.append(dict(entry, confidence=confidence))
            row["pred"] = pred
    for source in ("combined", "dialogue", "archive"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for method in (*METHODS, *VARIANTS):
                m = metrics(sub, [r["pred"][method] for r in sub])
                summary.append(dict(source=source, phase=phase, method=method, accuracy=m["primary"]/len(sub), **m))
    write("memoria_combined_predictions.csv", records)
    write("memoria_combined_summary.csv", summary)


if __name__ == "__main__":
    run(sys.argv[1])
