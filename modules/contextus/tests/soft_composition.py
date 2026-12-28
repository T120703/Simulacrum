"""P4 paired comparisons using the same native Memoria evidence per unit."""
from math import prod
from tempfile import TemporaryDirectory
from pathlib import Path
import json
import sys
from factor_report import write, compose, validate
from factorized import DIR, TOPICS, config, metrics, read
from native_config import gate, pack, rule, cond
from memoria_scores import worker
from soft_scores import events

WEIGHTS = (.4,.3,.3)
LIMIT = .70
METHODS = ("arithmetic","geometric","minimum")


def combine(values, method):
    if method=="minimum":
        return min(values)
    if method=="arithmetic":
        return sum(v*w for v,w in zip(values,WEIGHTS,strict=True))
    if method=="geometric":
        return prod(v**w for v,w in zip(values,WEIGHTS,strict=True))
    raise ValueError(method)


def rank(unit, method, question):
    candidates=[]
    for topic in (*TOPICS,"none"):
        for op in ("ask","request","inform","confirm"):
            act = "ask" if op in ("ask","request") or (op=="confirm" and question) else "give"
            info = "requested" if act=="ask" else "available"
            values = unit["topic_"+topic],unit["operator_"+op],unit["information_"+info]
            label = act+"_"+topic if topic!="none" else "other"
            candidates.append((combine(values,method),combine(values,"arithmetic"),label,op))
    return max(candidates)


def setup():
    cfg=config()
    signals=json.loads(json.dumps(cfg["whole"]))
    signals.update(gates=signals["gates"][:2],packs=signals["packs"][:2],records=[])
    cfg["signals"]=signals
    rules=[]
    for topic in TOPICS:
        for act in ("ask","give"):
            pair=act+"_"+topic
            rules.append(rule(pair,cond("winner","eq",pair),cond("score","ge",LIMIT)))
    cfg["accept"]=dict(schema_version=1,packs=[pack("decision",rules)],gates=[gate(0,"decision")])
    return cfg


def run(binary):
    cfg=setup()
    prior={(x["id"],x["stage"]):x for x in read("natural/factors/predictions.csv")}
    scores=map(json.loads,(DIR/"soft_scores.jsonl").read_text().splitlines())
    original=map(json.loads,(DIR/"events.jsonl").read_text().splitlines())
    rows,records,trace=[],[],[]
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"config.json"
        path.write_text(json.dumps(cfg))
        with worker(binary,path) as call:
            for row,e,raw in zip(events(),original,scores,strict=True):
                assert row["id"]==e["id"]==raw["id"]
                if e["reset"]:
                    memories={k:{} for k in ("P3",*METHODS)}
                text=row["clean"]
                units=raw["units"]
                pred={"P0":(set(e["base"]),e["primary"]),"P1":compose(units,"p1"),"P2":compose(units,"p2")}
                pred["P3"]=validate(call,text,memories["P3"],pred["P2"])
                for method in METHODS:
                    pairs=[]
                    for i,u in enumerate(units):
                        score,_,label,operator=rank(u,method,"?" in text)
                        hits,=call("accept",text,dict(winner=label,score=str(score)))
                        assert set(hits)==({label} if score>=LIMIT and label!="other" else set())
                        pairs.extend(hits)
                        if e["scored"]:
                            trace.append(dict(id=row["id"],unit=i,method=method,winner=label,
                                              operator=operator,score=score,accepted=int(bool(hits))))
                    direct=set(pairs),pairs[0] if pairs else "other"
                    pred[method+"_raw"]=direct
                    pred[method]=validate(call,text,memories[method],direct)
                if not e["scored"]:
                    continue
                for stage,(pairs,primary) in pred.items():
                    entry=dict(id=row["id"],stage=stage,label=row["label"],primary=primary,
                               gold=" ".join(sorted(row["target"])),pairs=" ".join(sorted(pairs)))
                    if stage.startswith("P"):
                        assert entry==prior[row["id"],stage]
                    records.append(entry)
                row["pred"]=pred
                rows.append(row)
    summary=[]
    for group in ("regression","dialogue","archive","holdout"):
        sub=[r for r in rows if r["source"]==group or (group=="regression" and r["source"]!="holdout")]
        for stage in pred:
            m=metrics(sub,[r["pred"][stage] for r in sub])
            summary.append(dict(group=group,stage=stage,accuracy=m["primary"]/len(sub),**m))
    write("soft_summary.csv",summary)
    write("soft_predictions.csv",records)
    write("soft_units.csv",trace)
    (DIR/"soft_gate.json").write_text(json.dumps(cfg["accept"],indent=2)+"\n")


if __name__=="__main__":
    run(sys.argv[1])
