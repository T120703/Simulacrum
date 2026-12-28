"""Prepare and score independent clause embeddings on the frozen dataset."""
import json
import re
import sys
from score_clauses import BOUNDARY, DOCS, NO_ANSWER, TOPICS, EXTRA, read, speech_act


def requests():
    texts = {str(x["case"]): x for name in ("intent_results", "intent_reverse")
             for x in json.loads((DOCS / (name + ".json")).read_text())}
    for row in read("intent_bias.csv"):
        case, phase = row["case"], row["phase"]
        clean = re.sub(r"[*_`#]+", "", texts[case][phase].casefold()).strip()
        spans = [s for s in BOUNDARY.split(clean) if s.strip()]
        for i, span in enumerate([clean] + spans):
            yield dict(case=case, phase=phase, index=i, text=span)


if __name__ == "__main__" and sys.argv[1:] == ["prepare"]:
    for item in requests():
        print(json.dumps(item, ensure_ascii=False))


def evaluate(path):
    import csv
    import math
    from itertools import zip_longest
    from score_clauses import mixed

    groups = {}
    keys = {a + t for a in ("ask_", "give_") for t in TOPICS}
    with open(path) as data:
        for req, line in zip_longest(requests(), data):
            if req is None or line is None:
                raise ValueError("Missing or extra embedding")
            item = json.loads(line)
            if any(item[k] != v for k, v in req.items()) or item["dimension"] != 768:
                raise ValueError("Embedding alignment or dimension mismatch")
            scores = item["scores"]
            if set(scores) != keys or not all(math.isfinite(x) and abs(x) <= 1.00001 for x in scores.values()):
                raise ValueError("Invalid cosine scores")
            groups.setdefault((item["case"], item["phase"]), []).append(item)

    modes = ("rules", "whole", "local", "hybrid", "nearest")
    results = []
    for row in read("intent_clauses.csv"):
        phase = "input" if row["group"] == "input" else "output"
        whole, *spans = groups.pop((row["case"], phase))
        prior = row["previous_primary"]
        pairs = {k: set() for k in modes}
        for span in spans:
            text, scores = span["text"], span["scores"]
            if phase == "output" and NO_ANSWER.search(text):
                continue
            topics = {t for t in TOPICS if re.search(TOPICS[t], text) or re.search(EXTRA[t], text)}
            if not topics:
                continue
            prefix = speech_act(text, phase, 0)[1]
            pairs["nearest"].add(max(scores, key=scores.get))
            for t in topics:
                choices = ("ask_" + t, "give_" + t)
                pairs["rules"].add(prefix + t)
                pairs["whole"].add(max(choices, key=whole["scores"].get))
                pairs["local"].add(max(choices, key=scores.get))
                pairs["hybrid"].add(max(choices, key=lambda k: scores[k] + 0.05 * k.startswith(prefix)))
        result = {k: row[k] for k in ("case", "group", "label", "gold")}
        result["spans"] = len(spans)
        for mode, found in pairs.items():
            if not found and prior != "other":
                found.add(prior)
            result[mode] = " ".join(sorted(found))
            result[mode + "_primary"] = next(iter(found)) if prior != "other" and len(found) == 1 else prior
        if result["rules"] != row["clauses"] or result["rules_primary"] != row["clauses_primary"]:
            raise ValueError("Clause reference drift")
        results.append(result)
    if groups or len(results) != 80:
        raise ValueError("Incomplete evaluation")
    writer = csv.DictWriter(sys.stdout, fieldnames=list(results[0]), lineterminator="\n")
    writer.writeheader()
    writer.writerows(results)
    for group in ("input", "output", "scripted"):
        for mode in modes:
            tp = fp = fn = correct = exact = detected = called = actual = 0
            for row in results:
                if row["group"] != group:
                    continue
                gold, pred = set(row["gold"].split()), set(row[mode].split())
                correct += row[mode + "_primary"] == row["label"]
                exact += gold == pred
                tp += len(gold & pred)
                fp += len(pred - gold)
                fn += len(gold - pred)
                actual += mixed(gold)
                called += mixed(pred)
                detected += mixed(gold) and mixed(pred)
            print(group, mode, "primary/exact", correct, exact, "TP/FP/FN", tp, fp, fn,
                  "F1", round(2*tp/(2*tp+fp+fn), 5), "mixed", detected, called, actual,
                  file=sys.stderr)


if __name__ == "__main__" and sys.argv[1:] != ["prepare"]:
    evaluate(sys.argv[1])
