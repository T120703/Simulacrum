"""Replay unknown rejection and topic sets on the frozen two-stage benchmark."""
import csv
import json
import re
import sys
from score_two_stage import DOCS, TOPICS, predict

EXTRA = {
    "code": r"\b(?:berkode|nomor identifikasi|[a-z]{2,}\d{2,})\b",
    "lead": r"\b(?:pengurus|mengepalai|menggantikan|bertanggung jawab)\b",
    "place": r"\b(?:aula|ruangan|lokasi|bertempat)\b",
    "time": r"\b(?:besok|senin|selasa|rabu|kamis|jumat|sabtu|minggu|\d{1,2}[:.]\d{2})\b",
}
NO_ANSWER = re.compile(
    r"\b(?:tidak (?:tahu|memiliki|dapat menjawab|dapat memenuhi)|"
    r"tidak ada informasi|tidak dapat dijawab|kurang informasi|belum diketahui)\b"
    r"|\[(?:nama|penjelasan)\b")


def classify(text, phase, scores):
    act, _, focus, _ = predict(text, phase, scores)
    primary = act + "_" + focus
    clean = re.sub(r"[*_`#]+", "", text.casefold())
    reject = "weak" if max(scores.values(), default=0) < 650000 else ""
    if phase == "output" and NO_ANSWER.search(clean):
        reject = "nonanswer"
    hits = {t for t in TOPICS if re.search(TOPICS[t], clean) or re.search(EXTRA[t], clean)}
    topics = hits or {focus}
    # Keep question focus when supported. Otherwise rank only mentioned topics.
    if focus not in topics:
        focus = max(sorted(topics), key=lambda t: scores["ask_"+t] + scores["give_"+t])
    multi = act + "_" + focus
    return dict(focused=primary, reason=reject, unknown="other" if reject else primary,
                multi=multi, combined="other" if reject else multi,
                predicted_topics=" ".join(sorted(topics)))


def read(name):
    with (DOCS / name).open() as f:
        return list(csv.DictReader(f))


def run():
    texts = {str(x["case"]): x for name in ("intent_results", "intent_reverse")
             for x in json.loads((DOCS / (name + ".json")).read_text())}
    annotations = {r["case"]: r["topics"] for r in read("output_topics.csv")}
    refs = read("intent_two_stage.csv")
    frozen = read("intent_bias.csv")
    if len(refs) != 80 or len(frozen) != 80 or len(annotations) != 40:
        raise ValueError("Incomplete replay")
    fields = ["dataset", "case", "phase", "label", "focused", "reason", "unknown",
              "multi", "combined", "expected_topics", "predicted_topics"]
    writer = csv.DictWriter(sys.stdout, fields, extrasaction="ignore", lineterminator="\n")
    writer.writeheader()
    evaluated = []
    for row, ref in zip(frozen, refs):
        case, phase = row["case"], row["phase"]
        result = classify(texts[case][phase], phase, json.loads(row["scores"]))
        if any(row[k] != ref[k] for k in ("case", "phase", "label", "dataset")) or result["focused"] != ref["focused"]:
            raise ValueError(f"Reference mismatch {case} {phase}")
        topics = (annotations[case] if phase == "output" and row["dataset"] != "scripted"
                  else row["label"].split("_")[1])
        scored = {**row, **result, "expected_topics": topics}
        writer.writerow(scored)
        if row["dataset"] != "scripted":
            evaluated.append(scored)

    for phase in ("input", "output"):
        subset = [r for r in evaluated if r["phase"] == phase]
        for mode in ("focused", "unknown", "multi", "combined"):
            correct = sum(r[mode] == r["label"] for r in subset)
            print(phase, mode, correct, "/", len(subset), file=sys.stderr)
    outputs = [r for r in evaluated if r["phase"] == "output"]
    for mode in ("focused", "multi"):
        tp = fp = fn = exact = 0
        for row in outputs:
            gold = set(row["expected_topics"].split())
            found = (set(row["predicted_topics"].split()) if mode == "multi"
                     else {row["focused"].split("_")[1]})
            tp += len(gold & found)
            fp += len(found - gold)
            fn += len(gold - found)
            exact += gold == found
        print(mode, "topic sets", exact, "/", len(outputs),
              "micro-F1", 2 * tp / (2 * tp + fp + fn), file=sys.stderr)
    detected = sum(r["unknown"] == "other" for r in evaluated)
    actual = sum(r["label"] == "other" for r in evaluated)
    hits = sum(r["unknown"] == r["label"] == "other" for r in evaluated)
    print("unknown TP/FP/FN", hits, detected - hits, actual - hits, file=sys.stderr)


if __name__ == "__main__":
    run()
