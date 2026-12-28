"""Run the production turn pipeline on the archived E25 dialogues."""
import csv
import json
import subprocess
import sys
from fusion_benchmark import load
from fusion_cross import cross
from fusion_data import evaluation, DIR


def check(binary, model, group):
    events = {"old": evaluation, "cross": cross, "benchmark": load}[group]
    prefix = "E32" if group == "benchmark" else "prior"
    with (DIR / (prefix + "_general_predictions.csv")).open() as f:
        reference = {r["id"]: r for r in csv.DictReader(f) if r["model"] == "E25"}
    count = 0
    errors = []
    with subprocess.Popen([binary, model, "replay"], stdin=subprocess.PIPE,
                          stdout=subprocess.PIPE, text=True) as child:
        for row, reset, scored in events():
            phase = row["phase"]
            query = dict(reset=reset, input="", output="")
            query[phase] = row["clean"]
            print(json.dumps(query), file=child.stdin, flush=True)
            values = json.loads(child.stdout.readline())[int(phase=="output")]
            if not scored:
                continue
            expected = reference[row["id"]]
            if (set(values) != set(expected["pairs"].split()) or
                    next(iter(values), "other") != expected["primary"]):
                errors.append((row["id"], values, expected["pairs"], expected["primary"]))
                print(errors[-1], flush=True)
            count += 1
            if count % 50 == 0:
                print(group, count, flush=True)
        child.stdin.close()
        assert child.wait() == 0
    print(group, count, "mismatches", len(errors))
    assert count == {"old":105,"cross":48,"benchmark":800}[group] and not errors


if __name__ == "__main__":
    check(*sys.argv[1:])
