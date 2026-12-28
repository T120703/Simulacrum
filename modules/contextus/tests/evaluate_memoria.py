"""Run frozen Memoria settings on the original natural data, preserving earlier outputs."""
import json
import sys
from calibrate_memoria import FROZEN, METHODS, definitions
from context_natural import histories
from memoria_scores import CASES, worker
from native_config import OUT
from native_natural import recognize, write
from natural import dataset, key, metrics, read


def run(binary):
    path = OUT/"memoria_calibrated_definitions.json"
    params = json.loads(FROZEN.read_text())["parameters"]
    assert json.loads(path.read_text()) == definitions(params)
    rows = dataset()
    training = {key(x["text"]) for x in json.loads(CASES.read_text())}
    assert len(rows) == 81 and not training.intersection(key(x["text"]) for x in rows)
    refs = {(x["id"],x["method"]): x for x in read("natural/native/memoria_predictions.csv")}
    records, summary = [], []
    with worker(binary, path) as call:
        for r, h in zip(rows, histories(rows), strict=True):
            if not h or r["source"] == "archive":
                memory = {}
                if h:
                    recognize(call, h[0], memory, METHODS)
            pred, confidence = recognize(call, r, memory, METHODS)
            for m in METHODS:
                ref = refs[r["id"], m]
                assert (r["target"], r["label"], r["phase"], h[0]["id"] if h else "") == (
                    set(ref["gold"].split()), ref["label"], ref["phase"], ref["previous"])
                if abs(confidence-float(ref["confidence"])) > 1e-4:
                    raise ValueError(f"Memoria score drift at {r['id']}")
                pred["original_"+m] = set(ref["pairs"].split()), ref["primary"]
                pairs, primary = pred[m]
                records.append(dict(id=r["id"], previous=ref["previous"], method=m,
                                    phase=r["phase"], label=r["label"], gold=ref["gold"],
                                    primary=primary, pairs=" ".join(sorted(pairs)), confidence=confidence,
                                    original_primary=ref["primary"], original_pairs=ref["pairs"]))
            r["pred"] = pred
    for source in ("combined", "dialogue", "archive"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for m in rows[0]["pred"]:
                scores = metrics(sub, [r["pred"][m] for r in sub])
                summary.append(dict(source=source, phase=phase, method=m, accuracy=scores["primary"]/len(sub),
                                    **scores))
    write("memoria_calibrated_predictions.csv", records)
    write("memoria_calibrated_summary.csv", summary)


if __name__ == "__main__":
    run(sys.argv[1])
