"""Replay two-stage intent classification on frozen Indonesian utterances."""
import csv
import json
import re
import sys
from score_linguistic import DOCS, classify

TOPICS = {
    "code": r"\b(kode|id|pengenal|identifikasi)\b",
    "time": r"\b(waktu|kapan|jam|pukul|jadwal|hari|tanggal)\b",
    "place": r"\b(lokasi|tempat|ruang|ruangan|di mana|dimana|ke mana)\b",
    "lead": r"\b(ketua|pemimpin|memimpin|dipimpin|penanggung jawab|pic|mengepalai)\b",
}


def predict(text, phase, scores):
    ranked = sorted(scores.values(), reverse=True)
    gap = ranked[0] - ranked[1] if len(ranked) >= 2 else 50000
    cue, prefix, _ = classify(text, phase, gap)
    act = prefix.rstrip("_")
    # Compare like-for-like pairs only, without consulting the predicted act.
    pairs = {t: (scores["ask_" + t] + scores["give_" + t]) / 2
             for t in TOPICS if "ask_" + t in scores and "give_" + t in scores}
    topic = max(pairs, key=pairs.get, default="unknown")
    focused = topic
    if cue == "question":
        last = re.split(r"(?<=[.!?])\s+|\n+", text.casefold().strip())[-1]
        hits = [t for t in pairs if re.search(TOPICS[t], last)]
        if len(hits) == 1:
            focused = hits[0]
    return act, topic, focused, len(pairs)


def run():
    texts = {}
    for name in ("intent_results", "intent_reverse"):
        for item in json.loads((DOCS / (name + ".json")).read_text()):
            texts[str(item["case"])] = item
    with (DOCS / "intent_bias.csv").open() as f:
        rows = list(csv.DictReader(f))
    with (DOCS / "intent_linguistic.csv").open() as f:
        reference = list(csv.DictReader(f))
    if len(rows) != 80 or len(reference) != len(rows):
        raise ValueError("Incomplete replay")
    fields = ["dataset", "case", "phase", "label", "baseline", "soft", "adaptive",
              "linguistic", "act", "topic", "focused_topic", "pairs", "two_stage", "focused"]
    writer = csv.DictWriter(sys.stdout, fields, extrasaction="ignore", lineterminator="\n")
    writer.writeheader()
    for row, ref in zip(rows, reference):
        if any(row[k] != ref[k] for k in ("case", "dataset", "phase", "label")):
            raise ValueError("Mismatched reference")
        phase = row["phase"]
        text = texts[row["case"]][phase]
        act, topic, focused, count = predict(text, phase, json.loads(row["scores"]))
        writer.writerow(dict(ref, act=act, topic=topic, focused_topic=focused, pairs=count,
                             two_stage=act + "_" + topic, focused=act + "_" + focused))


if __name__ == "__main__":
    run()
