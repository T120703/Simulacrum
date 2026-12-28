"""Retrieve a separate similarity per explicit out-of-domain example."""
import json, sys
from tempfile import TemporaryDirectory
from pathlib import Path
from evidence_fusion import training, evaluation, DIR, OUT, worker
from strategy_ablation import NEGATIVES


def collect(binary,extra=None):
    config=json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    for engine in ("whole","clauses"):
        for rec in config[engine]["records"]:
            rec["examples"]=[NEGATIVES[rec["key"]]]
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"negative.json"
        path.write_text(json.dumps(config))
        with worker(binary,path) as call, (DIR/("negative.jsonl" if extra is None else "cross_negative.jsonl")).open("w") as out:
            for events in ((training(),evaluation()) if extra is None else (extra,)):
                for r,_,scored in events:
                    if not scored: continue
                    hits,=call("whole",r["clean"],{})
                    scores={k:hits[k] for k in NEGATIVES}
                    print(json.dumps(dict(id=r["id"],scores=scores)),file=out,flush=True)


if __name__=="__main__":
    collect(sys.argv[1])
