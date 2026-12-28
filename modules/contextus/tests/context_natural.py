"""Independent context ablations on the frozen natural benchmark."""
import json
import re
import sqlite3
import sys
import natural
from natural import DOCS, OUT, dataset, digest, metrics, read, save, worker
from ablation700 import clauses, classify_extensions, NEED

CACHE = OUT / "previous_scores.json"


def histories(rows):
    # Deduplication removed some prompts. Restore context only, never score them twice.
    path = DOCS.parents[2] / "legacy/data/lam/memory/turn_stream.sqlite"
    db = sqlite3.connect(path.resolve().as_uri() + "?immutable=1", uri=True)
    try:
        prompts = dict(db.execute("SELECT turn_id, content FROM turn_stream WHERE role='user' AND turn_id <= 68"))
    finally:
        db.close()
    for i, r in enumerate(rows):
        if r["source"] == "dialogue":
            yield [] if r["id"].endswith(".1") else [rows[i-1]]
        elif r["phase"] == "input":
            yield []
        else:
            j = int(r["id"][1:])-1
            text = prompts[j]
            yield [dict(id=f"A{j}", text=text, phase="input",
                        clean=re.sub(r"[*_`#]+", "", text.casefold()).strip())]


def joined(prev, r):
    return prev["clean"] + "\n" + r["clean"]


def collect_context(rows, history, binary):
    texts = sorted({joined(h[0], r) for r, h in zip(rows, history, strict=True) if h})
    with worker(binary, "resolved") as embed:
        scores = {digest(t): embed(t) for t in texts}
    CACHE.write_text(json.dumps(scores, sort_keys=True, indent=1) + "\n")


def explicit(r):
    return {topic for _, topics in clauses(r) for topic in topics}


def topics(pred):
    return {pair.split("_")[1] for pair in pred[0]}


def single(act, topic):
    label = act + "_" + topic
    return {label}, label


def inherit(r, base, previous):
    # Only inherit a single predicted topic on an elliptical turn.
    last = topics(previous)
    if explicit(r) or len(last) != 1:
        return base
    act = "ask" if question(r["clean"]) else "give"
    return single(act, next(iter(last)))


def question(text):
    return "?" in text or NEED.search(text) or re.search(
        r"\b(?:apa|siapa|kapan|berapa|mana|bagaimana)\b", text)


def state_step(r, base, state):
    # State is local to a conversation. Pending questions expire after one reply.
    pending, focus = state
    text = r["clean"]
    mentioned = explicit(r)
    pred = base
    confirm = re.match(r"^(?:iya|ya|betul|benar|bukan|nggak|salah)\b", text)
    correction = re.search(r"\b(?:ralat|maksudku|koreksi|salah|seharusnya|ternyata)\b", text)
    if not question(text) and not re.search(r"\b(?:terima kasih|makasih|belum tahu|tidak tahu)\b", text):
        if (confirm or correction) and len(focus) == 1 and not mentioned - focus:
            pred = single("give", next(iter(focus)))
        elif pending:
            answered = pending & mentioned if mentioned else pending
            if len(answered) == 1:
                topic = next(iter(answered))
                extra = {p for p in base[0] if p.split("_")[1] in mentioned - answered}
                pred = (extra | {"give_" + topic}, "give_" + topic)
    pending = {p[4:] for p in pred[0] if p.startswith("ask_")}
    return pred, (pending, topics(pred) or focus)


def run():
    rows = dataset()
    history = list(histories(rows))
    if len(sys.argv) > 1:
        collect_context(rows, history, sys.argv.pop())
    cache = json.loads(CACHE.read_text())
    scores = natural.collect(rows)
    refs = {(x["id"], x["method"]): x for x in read("natural/predictions.csv")}
    threshold, = {float(x["threshold"]) for x in refs.values()}
    records, summary = [], []
    for r, h in zip(rows, history, strict=True):
        old = natural.decisions(r, scores, threshold)
        pred = {k: old[k] for k in ("implicit_open_set", "selective_both")}
        for name, (pairs, primary) in pred.items():
            ref = refs[r["id"], name]
            assert (pairs, primary, r["target"], r["label"]) == (
                set(ref["pairs"].split()), ref["primary"], set(ref["gold"].split()), ref["label"])
        base = pred["implicit_open_set"]
        if not h or r["source"] == "archive":
            state = (set(), set())
            previous = (set(), "other")
            if h:
                previous = natural.decisions(h[0], scores, threshold)["implicit_open_set"]
                _, state = state_step(h[0], previous, state)
        pred["previous_turn"] = base
        if h:
            # Context changes whole-turn confidence and prior, never clause labels directly.
            sim = cache[digest(joined(h[0], r))]
            prior = natural.prior_decision(r["text"], r["phase"],
                                           {k: int(v*1e6) for k, v in sim.items()})["combined"]
            pred["previous_turn"] = (classify_extensions(dict(r, prior=prior), scores, implicit=True)
                                     if max(sim.values()) >= threshold else (set(), "other"))
        pred["topic_inheritance"] = inherit(r, base, previous)
        pred["dialogue_state"], state = state_step(r, base, state)
        previous = base
        r["pred"] = pred
        for name, (pairs, primary) in pred.items():
            records.append(dict(id=r["id"], previous=h[0]["id"] if h else "", phase=r["phase"],
                                method=name, label=r["label"], gold=" ".join(sorted(r["target"])),
                                primary=primary, pairs=" ".join(sorted(pairs))))
    for source in ("dialogue", "archive", "combined"):
        for phase in ("all", "input", "output"):
            sub = [r for r in rows if source in (r["source"], "combined") and phase in (r["phase"], "all")]
            for name in pred:
                m = metrics(sub, [r["pred"][name] for r in sub])
                summary.append(dict(source=source, phase=phase, method=name,
                                    accuracy=m["primary"]/len(sub), **m))
    save("context_predictions.csv", records)
    save("context_summary.csv", summary)


if __name__ == "__main__":
    run()
