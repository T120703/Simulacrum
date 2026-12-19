"""Replay Indonesian speech-act cues against frozen Contextus candidate scores."""
import csv
import json
from pathlib import Path
import re
import sys

DOCS = Path(__file__).resolve().parents[1] / "docs"
QUESTIONS = re.compile(r"\b(apa(kah)?|siapa(kah)?|kapan|berapa|mana|bagaimana|mengapa|kenapa)\b")
REQUEST = re.compile(r"^(tolong|mohon|sebutkan|jelaskan|beri tahu|carikan|"
                     r"(aku|saya|kami) (lupa|perlu|butuh|ingin tahu|mau tahu)|"
                     r"(bisa|boleh|dapat)(kah)? (aku |saya )?(tahu|minta|cek|ingatkan|cari))\b")
STATEMENT = re.compile(r"\b(adalah|ialah|yaitu|bernama|berkode|dipimpin|menggantikan|"
                       r"diundur|dijadwalkan|pindah|berlokasi|akan|pukul|di ruang|"
                       r"(aku|saya|kami) (baru|sudah|telah))\b")


def classify(text, phase, gap):
    clean = re.sub(r'[*_`#]+', '', text.casefold()).strip()
    last = re.split(r'(?<=[.!?])\s+|\n+', clean)[-1].strip()
    if last.rstrip('”"\' )').endswith('?'):
        return "question", "ask_", 50000
    if REQUEST.search(clean):
        return "request", "ask_", 50000
    if QUESTIONS.search(last) and not STATEMENT.search(last) and len(last.split()) <= 15:
        return "interrogative", "ask_", 50000
    if STATEMENT.search(clean):
        return "statement", "give_", 50000
    return "fallback", "ask_" if phase == "input" else "give_", max(0, 50000 - gap)


def run():
    texts = {}
    for name in ("intent_results", "intent_reverse"):
        for item in json.loads((DOCS / (name + ".json")).read_text()):
            texts[str(item["case"])] = item
    with (DOCS / "intent_bias.csv").open() as f:
        frozen = list(csv.DictReader(f))
    with (DOCS / "intent_adaptive.csv").open() as f:
        reference = list(csv.DictReader(f))
    if len(frozen) != 80 or len(reference) != len(frozen):
        raise ValueError("Incomplete replay")
    writer = csv.DictWriter(sys.stdout, fieldnames=[*reference[0], "cue", "prefix", "weight", "linguistic"],
                            lineterminator="\n")
    writer.writeheader()
    for row, old in zip(frozen, reference):
        phase = row["phase"]
        item = texts[row["case"]]
        if any(row[k] != old[k] for k in ("case", "phase", "dataset", "label", "baseline", "soft")) or (
                item["expected" if phase == "input" else "output_label"] != row["label"]):
            raise ValueError("Mismatched replay cases")
        scores = json.loads(row["scores"])
        cue, prefix, weight = classify(item[phase], phase, int(old["gap"] or 50000))
        prediction = max(scores, default="none", key=lambda k: (
            scores[k] + (weight if k.startswith(prefix) else 0), scores[k]))
        writer.writerow(dict(old, cue=cue, prefix=prefix, weight=weight, linguistic=prediction))


if __name__ == "__main__":
    run()
