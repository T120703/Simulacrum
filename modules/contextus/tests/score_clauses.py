"""Compare utterance and clause-level act/topic sets on frozen Contextus texts."""
import csv
import json
import re
import sys
from score_linguistic import classify as speech_act
from score_unknown_multi import DOCS, EXTRA, NO_ANSWER, TOPICS, classify, read

BOUNDARY = re.compile(r"(?<=[.!?])\s+|\n+|\s*,?\s+\b(?:namun|tetapi|sedangkan|lalu|dan kemudian)\b\s+|"
                      r"[,;]\s+(?=(?:apakah|siapa|kapan|di mana|berapa|tolong|bisakah)\b)")


def extract(text, phase, prior, split):
    clean = re.sub(r"[*_`#]+", "", text.casefold()).strip()
    spans = BOUNDARY.split(clean) if split else [clean]
    pairs = set()
    trace = []
    for span in spans:
        if not span or (phase == "output" and NO_ANSWER.search(span)):
            continue
        topics = {t for t in TOPICS if re.search(TOPICS[t], span) or re.search(EXTRA[t], span)}
        if not topics:
            continue
        _, prefix, _ = speech_act(span, phase, 0)
        local = {prefix + t for t in topics}
        pairs.update(local)
        trace.append((span, sorted(local)))
    if not pairs and prior != "other":
        pairs.add(prior)
    # Preserve the original decision on ambiguity, including unknown rejection.
    primary = prior
    if prior != "other" and len(pairs) == 1:
        primary = next(iter(pairs))
    return primary, pairs, trace


def mixed(pairs):
    return len({p.split("_")[0] for p in pairs}) > 1


def report(rows):
    for group in ("input", "output", "scripted"):
        subset = [r for r in rows if r["group"] == group]
        for method in ("previous", "unsplit", "clauses"):
            tp = fp = fn = exact = primary = detected = positives = actual = 0
            for row in subset:
                gold, pred = row["gold"], row[method]
                primary += row[method + "_primary"] == row["label"]
                tp += len(pred & gold)
                fp += len(pred - gold)
                fn += len(gold - pred)
                exact += pred == gold
                actual += mixed(gold)
                positives += mixed(pred)
                detected += mixed(pred) and mixed(gold)
            print(group, method, len(subset), "primary", primary, "exact", exact,
                  "TP FP FN", tp, fp, fn, "F1", round(2*tp/(2*tp+fp+fn), 4),
                  "mixed hit/pred/gold", detected, positives, actual, file=sys.stderr)


def run():
    texts = {str(x["case"]): x for name in ("intent_results", "intent_reverse")
             for x in json.loads((DOCS / (name + ".json")).read_text())}
    annotations = {r["case"]: set(r["pairs"].split()) for r in read("output_acts.csv")}
    refs = read("intent_unknown_multi.csv")
    scores = read("intent_bias.csv")
    if len(refs) != 80 or len(scores) != 80 or len(annotations) != 40:
        raise ValueError("Incomplete dataset")
    rows = []
    for row, ref in zip(scores, refs):
        case, phase = row["case"], row["phase"]
        group = "scripted" if row["dataset"] == "scripted" else phase
        text = texts[case][phase]
        result = classify(text, phase, json.loads(row["scores"]))
        if any(row[k] != ref[k] for k in ("case", "phase", "label")) or any(
                result[k] != ref[k] for k in ("combined", "predicted_topics")):
            raise ValueError(f"Reference mismatch {case} {phase}")
        prior = result["combined"]
        prefix = prior.split("_")[0]
        previous = {prefix + "_" + t for t in result["predicted_topics"].split()} if prior != "other" else set()
        one, unsplit, _ = extract(text, phase, prior, False)
        primary, pairs, trace = extract(text, phase, prior, True)
        gold = annotations[case] if group == "output" else {row["label"]}
        rows.append(dict(case=case, group=group, label=row["label"], previous_primary=prior,
                         unsplit_primary=one, clauses_primary=primary, gold=gold, previous=previous,
                         unsplit=unsplit, clauses=pairs, trace=json.dumps(trace, ensure_ascii=False)))
    report(rows)
    writer = csv.DictWriter(sys.stdout, fieldnames=list(rows[0]), lineterminator="\n")
    writer.writeheader()
    for row in rows:
        writer.writerow({k: " ".join(sorted(v)) if isinstance(v, set) else v for k, v in row.items()})


if __name__ == "__main__":
    run()
