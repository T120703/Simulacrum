"""Collect native Memoria evidence once per utterance for calibration."""
from contextlib import contextmanager
import json
import re
import subprocess
import sys
from native_config import OUT, TOPICS, configs

CASES = OUT.parents[1] / "benchmark700/cases.json"
CACHE = OUT / "memoria700.jsonl"


@contextmanager
def worker(binary, path):
    with subprocess.Popen([binary, path, "memoria"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          text=True, bufsize=1) as proc:
        def call(engine, text, state):
            print(json.dumps(dict(engine=engine, text=text, state=state)), file=proc.stdin, flush=True)
            return json.loads(proc.stdout.readline())
        try:
            yield call
        finally:
            proc.stdin.close()
        if proc.wait():
            raise RuntimeError("Memoria worker failed")


def collect(binary):
    rows = json.loads(CASES.read_text())
    path = OUT/"definitions.json"
    assert len(rows) == 700 and json.loads(path.read_text()) == configs()
    with worker(binary, path) as call, CACHE.open("w") as f:
        for r in rows:
            text = re.sub(r"[*_`#]+", "", r["text"].casefold()).strip()
            whole, = call("whole", text, {})
            state = {} if set(TOPICS) & whole.keys() else {"no_topic": "1"}
            units = call("clauses", text, state)
            print(json.dumps(dict(id=r["id"], whole=whole, units=units)), file=f, flush=True)
            if r["id"] % 100 == 0:
                print(r["id"], flush=True)


if __name__ == "__main__":
    collect(sys.argv[1])
