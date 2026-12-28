"""Compare fixed E30 and E31 policies on prior sets and the frozen E32 benchmark."""
import csv
import json
import sys
import numpy as np
from fusion_benchmark import load, cases
from fusion_cross import cross
from fusion_multi import retrieve_extra, EXTRA
from fusion_stability import attach
from fusion_trials import (DIR, OUT, worker, evidence, evaluation, evaluate_models,
                           cpp, save, metrics, predict)


def policies():
    models=json.loads((DIR/"filters_models.json").read_text())
    models["E30"]=dict(models["E28"],filter="conditional",cutoff=.90,tolerance=.02)
    for method in ("median","mean","weighted"):
        models["E31_"+method]=dict(models["E29"],filter="aggregate",method=method)
    return models


def add_extra(rows,path):
    data=json.loads(path.read_text())
    assert data["examples"]==EXTRA
    for r in rows:
        if r["id"] in data["scores"]:
            r["sample"]["extra"]=data["scores"][r["id"]]


def run(binary,scorer,mode):
    assert mode in ("prior","E32")
    models=policies()
    path=DIR/"general_models.json"
    if mode=="prior":
        path.write_text(json.dumps(models,indent=2)+"\n")
    else:
        assert models==json.loads(path.read_text())
        assert list(cases())==json.loads((DIR/"benchmark32.json").read_text())
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        if mode=="prior":
            old=evidence(native,evaluation(),DIR/"eval.jsonl")
            fresh=evidence(native,cross(),DIR/"cross.jsonl")
            negatives=[json.loads(line) for line in (DIR/"negative.jsonl").read_text().splitlines()][700:]
            for r,d in zip(old,negatives,strict=True):
                assert r["id"]==d["id"]
                r["sample"]["negative"]=d["scores"]
            attach(fresh,DIR/"cross_negative.jsonl")
            rows=old+fresh
            add_extra(rows,DIR/"multi_negative.json")
            groups=[("combined",old),("E20",fresh)]
        else:
            rows=evidence(native,load(),DIR/"benchmark32_pos.jsonl")
            assert len(rows)==800
            attach(rows,DIR/"benchmark32_neg.jsonl")
            groups=[("E32",rows)]
    if mode=="E32":
        # First pass identifies proposals using only the old E18 and E22 decisions.
        result=cpp(scorer,rows,DIR/"transfer_models.json")
        queries={}
        for r,o in zip(rows,result,strict=True):
            if any(a=="accept" and b!="accept" for a,b in zip(o["E22_agree"]["status"],o["E18"]["status"])):
                queries[r["id"]]=r["clean"]
        print("Recovery utterances",len(queries),flush=True)
        extra=DIR/"benchmark32_extra.json"
        retrieve_extra(binary,queries,extra)
        add_extra(rows,extra)
    records=evaluate_models(rows,scorer,path,models)
    if mode=="prior":
        with (DIR/"filters_predictions.csv").open() as f:
            assert list(csv.DictReader(f))==[r for r in records if not r["model"].startswith(("E30","E31"))]
    audit=[]
    for r,f in zip(rows,cpp(scorer,rows),strict=True):
        assert r["E25"][0]<=r["E30"][0]<=r["E27"][0]
        assert r["E30"][0]==r["E25"][0] | (r["E30"][0] & r["E24"][0])
        for name in ("E31_mean","E31_median","E31_weighted"):
            assert r["E29"][0]<=r[name][0]<=r["E22_agree"][0]
        for key in sorted(r["E22_agree"][0]-r["E18"][0]):
            x=np.array(f["features"][f["keys"].index(key)])
            vals=[x[21],*r["sample"]["extra"][key]]
            audit.append(dict(id=r["id"],key=key,correct=int(key in r["target"]),
                              probability=predict(x,models["E24"]["classifier"]),residual=x[22],
                              median=x[0]-np.median(vals),mean=x[0]-np.mean(vals),
                              weighted=x[0]-np.average(vals,weights=[2,1,1]),
                              **{name:int(key in r[name][0]) for name in
                                 ("E24","E25","E27","E29","E30","E31_median","E31_mean","E31_weighted")}))
    summary=[]
    for group,sub in groups:
        for name in ["E0",*models]:
            m=metrics(sub,[r[name] for r in sub])
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),**m))
    save(mode+"_general_summary.csv",summary)
    save(mode+"_general_predictions.csv",records)
    if audit:
        save(mode+"_general_candidates.csv",audit)


if __name__=="__main__":
    run(*sys.argv[1:])
