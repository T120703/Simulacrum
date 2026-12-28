"""Score new utterances and ambiguous spans through the real embedding worker."""
import json
import sys
from benchmark_conditional import classify, worker
from dataset700 import OUT, build


def spans(r):
    parts = [r["text"].casefold()]
    def capture(text):
        parts.append(text)
        return {a+t: 0 for a in ("ask_", "give_") for t in ("code","place","time","lead")}
    classify(r["text"], r["phase"], "other", "conditional", capture)
    return parts


if __name__ == "__main__":
    rows = build()
    assert rows == json.loads((OUT / "cases.json").read_text())
    texts = list(dict.fromkeys(s for r in rows if r["fold"] for s in spans(r)))
    print(len(texts), "unique texts", flush=True)
    with worker(sys.argv[1], "resolved") as score, (OUT / "scores.jsonl").open("w") as out:
        for text in texts:
            print(json.dumps(dict(text=text,scores=score(text)),ensure_ascii=False),file=out,flush=True)
