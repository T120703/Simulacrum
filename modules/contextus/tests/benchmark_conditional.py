"""Run timed Contextus clause policies against the real Machina embedding worker."""
import csv
import json
import math
import re
import subprocess
import sys
from contextlib import contextmanager
from time import perf_counter_ns

from score_clauses import BOUNDARY, DOCS, NO_ANSWER, TOPICS, EXTRA, read, speech_act
from score_linguistic import QUESTIONS, STATEMENT


@contextmanager
def worker(binary, mode):
    if mode == "rules":
        yield None
        return
    with subprocess.Popen([binary, "embed"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, bufsize=1) as proc:
        def score(text):
            proc.stdin.write(json.dumps({"text": text}) + "\n")
            line = proc.stdout.readline()
            if not line:
                raise RuntimeError("Embedding worker stopped")
            row = json.loads(line)
            scores = row["scores"]
            if (row["dimension"] != 768 or row["text"] != text or len(scores) != 8
                    or not all(math.isfinite(x) for x in scores.values())):
                raise ValueError("Invalid embedding result")
            return scores
        score("Pemanasan model sebelum pengukuran.")
        yield score
        proc.stdin.close()
        if proc.wait():
            raise RuntimeError("Embedding worker failed")


def resolve(scores, linguistic, candidate, minimum=0.70, margin=0.02):
    if candidate == linguistic:
        return linguistic
    if scores[candidate] >= minimum and scores[candidate] - scores[linguistic] >= margin:
        return candidate
    return linguistic


def classify(text, phase, prior, mode, score, resolver=resolve):
    clean = re.sub(r"[*_`#]+", "", text.casefold()).strip()
    pairs, calls = set(), []
    for index, span in enumerate((s for s in BOUNDARY.split(clean) if s.strip()), 1):
        scores = None
        if mode == "full":
            scores = score(span)
            calls.append(index)
        if phase == "output" and NO_ANSWER.search(span):
            continue
        topics = {t for t in TOPICS if re.search(TOPICS[t], span) or re.search(EXTRA[t], span)}
        if not topics:
            continue
        cue, prefix, _ = speech_act(span, phase, 0)
        ambiguous = cue == "fallback" or (
            STATEMENT.search(span) and ("?" in span or QUESTIONS.search(span)))
        if mode in ("eligible", "hybrid") or (mode in ("conditional", "resolved") and ambiguous):
            scores = score(span)
            calls.append(index)
        for topic in topics:
            if scores is None:
                pairs.add(prefix + topic)
            else:
                bonus = 0.05 if mode == "hybrid" else 0
                candidate = max(("ask_" + topic, "give_" + topic),
                                key=lambda k: scores[k] + bonus * k.startswith(prefix))
                if mode == "resolved":
                    candidate = resolver(scores, prefix + topic, candidate)
                pairs.add(candidate)
    if not pairs and prior != "other":
        pairs.add(prior)
    primary = next(iter(pairs)) if len(pairs) == 1 and prior != "other" else prior
    return primary, " ".join(sorted(pairs)), calls


def run(binary, modes):
    texts = {str(x["case"]): x for name in ("intent_results", "intent_reverse")
             for x in json.loads((DOCS / (name + ".json")).read_text())}
    rows = read("intent_clauses.csv")
    reference = read("intent_embeddings.csv")
    if len(rows) != 80 or len(reference) != len(rows):
        raise ValueError("Incomplete dataset")
    writer = csv.writer(sys.stdout, lineterminator="\n")
    writer.writerow(["mode", "case", "group", "label", "gold", "primary", "pairs", "calls", "indices", "ms"])
    for mode in modes:
        with worker(binary, mode) as score:
            for row, ref in zip(rows, reference):
                case, group = row["case"], row["group"]
                phase = "input" if group == "input" else "output"
                text = texts[case][phase]
                start = perf_counter_ns()
                primary, pairs, calls = classify(text, phase, row["previous_primary"], mode, score)
                elapsed = (perf_counter_ns() - start) / 1e6
                key = mode if mode in ("rules", "hybrid") else "local"
                if case != ref["case"] or group != ref["group"]:
                    raise ValueError("Mismatched case order")
                if mode not in ("conditional", "resolved") and (pairs != ref[key] or primary != ref[key+"_primary"]):
                    raise ValueError(f"Prediction drift {mode} {case} {phase}")
                writer.writerow([mode, case, group, row["label"], row["gold"], primary,
                                 pairs, len(calls), " ".join(map(str, calls)), elapsed])
                sys.stdout.flush()


if __name__ == "__main__":
    run(sys.argv[1], sys.argv[2:] or ("rules", "conditional", "eligible", "full", "hybrid"))
