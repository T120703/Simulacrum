"""Replay the accepted intent scores without changing the production recognizer."""
import csv
import json
from pathlib import Path
import sys

docs = Path(__file__).resolve().parents[1] / "docs"
MAX_BONUS = 50_000  # Contextus priorities are millionths of a score.


def replay(row):
    scores = json.loads(row["scores"])
    prefix = {"input": "ask_", "output": "give_"}[row["phase"]]
    ordered = sorted(scores.values(), reverse=True)
    gap = ordered[0] - ordered[1] if len(ordered) >= 2 else None
    bonus = max(0, MAX_BONUS - gap) if gap is not None else 0

    def predict(weight):
        # Ties after adjustment retain the higher original score.
        return max(scores, default="none", key=lambda key: (
            scores[key] + (weight if key.startswith(prefix) else 0), scores[key]))

    if predict(0) != row["baseline"] or predict(MAX_BONUS) != row["soft"]:
        raise ValueError(f"Reference mismatch in case {row['case']} {row['phase']}")
    return {**row, "gap": gap, "bonus": bonus, "fixed02": predict(20000),
            "adaptive": predict(bonus)}


with (docs / "intent_bias.csv").open() as source:
    rows = [replay(row) for row in csv.DictReader(source)]
if len(rows) != 80 or len({(r["case"], r["phase"]) for r in rows}) != 80:
    raise ValueError("Expected 80 distinct case/phase pairs")
writer = csv.DictWriter(sys.stdout, fieldnames=[k for k in rows[0] if k not in ("combo", "scores")],
                        extrasaction="ignore", lineterminator="\n")
writer.writeheader()
writer.writerows(rows)
