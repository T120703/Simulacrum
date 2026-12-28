"""Capture all native lane matches and check v0.1 winners and compositions."""
import json
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from factorized import config, DIR, dataset, histories, holdout, PROTOTYPES
from memoria_scores import worker


def events():
    rows = dataset()
    extra, h = holdout(rows)
    for row, prev in zip(rows+extra,list(histories(rows))+h,strict=True):
        if row["source"]=="archive":
            yield from prev
        yield row


def run(binary):
    cfg = config()
    for g in cfg["factors"]["gates"]:
        if g["mode"]=="semantic":
            g["scoring"]["top_k"]=5
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"cfg.json"
        path.write_text(json.dumps(cfg))
        with worker(binary,path) as native, (DIR/"soft_scores.jsonl").open("w") as f:
            for i,(r,old) in enumerate(zip(events(),map(json.loads,(DIR/"events.jsonl").read_text().splitlines()),strict=True)):
                assert old["id"]==r["id"]
                text=r["clean"]
                units=native("factors",text,{"question":"1"} if "?" in text else {})
                for hits, expected in zip(units,old["units"],strict=True):
                    for dim,vals in PROTOTYPES.items():
                        keys=[dim+"_"+v for v in vals]
                        assert max(keys,key=hits.__getitem__) in expected
                    assert all(abs(hits[k]-v)<1e-4 for k,v in expected.items())
                    assert {k for k in hits if k.startswith("p")}=={k for k in expected if k.startswith("p")}
                print(json.dumps(dict(id=r["id"],units=units)),file=f,flush=True)
                if i%25==0:
                    print(i,flush=True)


if __name__=="__main__":
    run(sys.argv[1])
