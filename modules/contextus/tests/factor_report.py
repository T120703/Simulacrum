"""Score P0–P3. Replay the frozen dialogue gates on P2 using an independent history."""
from factorized import (DIR, OUT, PROMPTS, TOPICS, dataset, histories, holdout,
                        read, metrics, update_memory, config, perf_counter)
from memoria_scores import worker
import csv
import json
import sys
from statistics import mean, median
from tempfile import TemporaryDirectory
from pathlib import Path


def write(name, rows):
    with (DIR/name).open("w",newline="") as f:
        writer=csv.DictWriter(f,fieldnames=list(rows[0]),lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def compose(units,stage):
    pairs = [k.split(".")[1] for u in units for k in u if k.startswith(stage+".")]
    return set(pairs), pairs[0] if pairs else "other"


def validate(call, text, memory, result):
    whole, = call("signals",text,{})
    topics = set(TOPICS) & whole.keys()
    state = {k:"1" for k in ("ask","block","confirm") if k in whole}
    for topic in TOPICS:
        if not topics or topics == {topic}:
            state["compatible."+topic] = "1"
    changes, = call("dialogue",text,{**state,**memory})
    for prefix in ("confirm.", "answer."):
        choice = [k.split(".")[1] for k in changes if k.startswith(prefix)]
        if choice:
            result = set(choice), choice[0]
            break
    update_memory(memory,result[0])
    return result


def score(binary):
    rows = dataset()
    extra,h = holdout(rows)
    events = []
    for r,prev in zip(rows+extra,list(histories(rows))+h,strict=True):
        events.extend(prev+[r] if r["source"]=="archive" else [r])
    refs = {x["id"]:x for x in read("natural/native/memoria_calibrated_predictions.csv")
            if x["method"]=="dialogue_state"}
    cfg = config()
    signals = json.loads(json.dumps(cfg["whole"]))
    signals.update(gates=signals["gates"][:2],packs=signals["packs"][:2],records=[])
    cfg["signals"]=signals
    records, factors, timing = [],[],[]
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"config.json"
        path.write_text(json.dumps(cfg))
        with worker(binary,path) as call:
            for r,e in zip(events,map(json.loads,(DIR/"events.jsonl").read_text().splitlines()),strict=True):
                assert r["id"]==e["id"]
                if e["reset"]:
                    memory={}
                units=e["units"]
                pred={"P0":(set(e["base"]),e["primary"]),"P1":compose(units,"p1"),"P2":compose(units,"p2")}
                start=perf_counter()
                pred["P3"]=validate(call,r["clean"],memory,pred["P2"])
                validation_ms=(perf_counter()-start)*1000
                if not e["scored"]:
                    continue
                if r["id"] in refs:
                    ref=refs[r["id"]]
                    assert pred["P0"]==(set(ref["pairs"].split()),ref["primary"])
                timing.append(dict(id=r["id"],p0_calls=e["baseline_calls"],p0_ms=e["baseline_ms"],
                                   factor_calls=e["calls"],factor_ms=e["ms"],validation_ms=validation_ms))
                r["pred"]=pred
                for m,(pairs,primary) in pred.items():
                    records.append(dict(id=r["id"],stage=m,label=r["label"],primary=primary,
                                        gold=" ".join(sorted(r["target"])),pairs=" ".join(sorted(pairs))))
                if "gold_factors" in r:
                    for dim,gold in zip(PROMPTS,r["gold_factors"],strict=True):
                        values = [k[len(dim)+1:] for unit in units for k in unit if k.startswith(dim+"_")]
                        factors.append(dict(id=r["id"],lane=dim,gold=gold,predicted=" ".join(values),
                                            correct=int(set(values)=={gold})))
    summary=[]
    for group in ("regression","dialogue","archive","holdout"):
        sub = rows if group=="regression" else [r for r in rows+extra if r["source"]==group]
        for m in pred:
            scores=metrics(sub,[r["pred"][m] for r in sub])
            summary.append(dict(group=group,stage=m,accuracy=scores["primary"]/len(sub),**scores))
    write("summary.csv",summary)
    write("predictions.csv",records)
    write("lanes.csv",factors)
    write("timings.csv",timing)
    for lane in PROMPTS:
        print(lane,sum(x["correct"] for x in factors if x["lane"]==lane))
    for field in list(timing[0])[1:]:
        print(field,median(x[field] for x in timing[:81]),sum(x[field] for x in timing[:81]))


if __name__=="__main__":
    score(sys.argv[1])
