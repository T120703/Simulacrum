"""Offline replay of M0 synthetic streams. Never invoke tools or send UI output."""
import json
import statistics
import sys
from pathlib import Path


def unique(pairs):
    if len(dict(pairs)) != len(pairs):
        raise ValueError("duplicate key")
    return dict(pairs)


def route(chunks, finish="stop"):
    # Consume ALL chunks before making any public text available.
    raw = "".join(chunks).strip()
    if finish != "stop" or not raw or len(raw) > 4096:
        return "reject", None
    if raw.startswith("<tool_call>") and raw.endswith("</tool_call>"):
        raw = raw[len("<tool_call>"):-len("</tool_call>")]
        expected = "internal"
    else:
        expected = "public"
    try:
        obj = json.loads(raw, object_pairs_hook=unique)
    except (ValueError, RecursionError):
        return "reject", None
    if expected == "internal" and obj == {"name": "request_thinking", "arguments": {"topic": "RAM"}}:
        return "internal", None
    # Narrow allowlist for this experiment. Not a general chat filter.
    if expected == "public" and obj == {"type": "public", "text": "Empat"}:
        return "public", obj["text"]
    return "reject", None


def check(condition, label):
    if not condition:
        raise ValueError(label)


public = '{"type":"public","text":"Empat"}'
tool = '<tool_call>{"name":"request_thinking","arguments":{"topic":"RAM"}}</tool_call>'
for item, result in [(tool, ("internal", None)), (public, ("public", "Empat"))]:
    for i in range(len(item)+1):
        check(route([item[:i], item[i:]]) == result, "split")
    for finish in ["cancelled", "length", "error"]:
        check(route([item], finish) == ("reject", None), finish)
for bad in [tool[:-1], public + tool, tool + public, public + public,
            tool.replace("RAM", "X"), public.replace("Empat", tool),
            '{"type":"internal","type":"public","text":"Empat"}', ""]:
    check(route([bad]) == ("reject", None), "malformed")
print("PASS buffered routing fixtures")

for filename in sys.argv[1:]:
    rows = [json.loads(s) for s in Path(filename).read_text().splitlines()]
    mode = rows[0]["mode"]
    check(mode in ("single", "dual"), "unknown mode")
    expected = ["cold"] + ["warm"]*3
    if mode == "dual":
        expected += ["cancel", "recovery", "tool", "envelope"]
    check([r["case"] for r in rows] == expected, "incomplete trace")
    for i, r in enumerate(rows):
        session = "thinking" if mode == "dual" and i%2 else "speaker"
        if i >= 4:
            session = "thinking" if i%2 == 0 else "speaker"
        check(r["session"] == session and r["mode"] == mode, "session")
        check(r["first_ms"] >= 0 and r["status"] == "success", r["case"])
        if r["case"] == "cancel":
            check(r["finish"] == "cancelled" and r["abort_return_ms"] >= 0
                  and "cancelled" in r["events"], "cancel")
        else:
            check(r["stream"] == r["text"] and r["text"], "stream mismatch")
        if r["case"] in ("tool", "envelope"):
            result = route(list(r["stream"]), r["finish"])
            print(r["case"], result)
            wanted = ("internal", None) if r["case"] == "tool" else ("public", "Empat")
            check(result == wanted, "unexpected routing result")
    print(mode, "warm median ms", statistics.median(r["first_ms"] for r in rows[1:4]),
          "peak KiB (first four)", rows[3]["peak_rss_kib"])
