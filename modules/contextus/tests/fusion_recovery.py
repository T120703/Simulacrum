"""E24-E26 restrict fallback to E22 agreement, preserving E18 acceptances."""
import csv
import json
import sys
import numpy as np
from fusion_cross import cross
from fusion_stability import attach
from evidence_fusion import fit, predict
from fusion_trials import (DIR, OUT, CACHE, training, evaluation, worker, evidence, cpp,
                           metrics, save, train_variant, evaluate_models)


def train(dev,features,models):
    def oof(base,p,y,rows,f):
        return p,y
    p,y=train_variant("E9a",dev,features,oof)
    k=models["E18"]["k"]
    cut=np.array([[models["E18"]["thresholds"][key] for key in f["keys"][:k]] for f in features])
    rejected=p[:,:k]<cut
    agreed=rejected.copy()
    for name in ("E3","E5"):
        scores,_=train_variant(name,dev,features,oof)
        agreed &= scores[:,:k]>=models[name]["accept"]
    x=np.array([f["features"][:k] for f in features])
    y=y[:,:k]
    # Both classes are needed, so train on all rejected top-k candidates.
    folds=np.array([r["fold"] for r in dev])
    prob=np.zeros_like(p[:,:k])
    for fold in np.unique(folds):
        test=folds==fold
        use=rejected & ~test[:,None]
        assert 0<y[use].sum()<use.sum()
        prob[test]=predict(x[test],fit(x[use],y[use]))
    def objective(t):
        accept=rejected & (prob>=t)
        tp=int((accept & y).sum())
        return 2*tp/int(accept.sum()+y[rejected].sum()),tp-int(accept.sum()),t
    score,_,threshold=max(objective(i/100) for i in range(1,100))
    print("rejected, positives, agreed, agreed positives, cutoff, F1",
          rejected.sum(),y[rejected].sum(),agreed.sum(),y[agreed].sum(),threshold,score)
    base=dict(models["E18"],policy="recover",floor=0)
    models["E24"]=dict(base,filter="learned",classifier=fit(x[rejected],y[rejected]),
                       cutoff=threshold,gate_f1=score,training_size=int(rejected.sum()),
                       positives=int(y[rejected].sum()))
    models["E25"]=dict(base,filter="negative")
    models["E26"]=dict(base,filter="clause")
    for name,mask in [("E24",prob>=threshold),("E25",x[:,:,22]>0),("E26",x[:,:,6]>0)]:
        models[name].update(recovery_tp=int((agreed & mask & y).sum()),
                            recovery_fp=int((agreed & mask & ~y).sum()))
        for field in ("oof_f1","oof_tp","oof_fp"):
            models[name].pop(field,None)


def main(binary,scorer,mode="recovery"):
    if mode not in ("recovery","filters"):
        raise ValueError(mode)
    prior="transfer" if mode=="recovery" else "recovery"
    models=json.loads((DIR/f"{prior}_models.json").read_text())
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        dev=evidence(native,training(),CACHE)
        old=evidence(native,evaluation(),DIR/"eval.jsonl")
        attach(dev+old,DIR/"negative.jsonl")
        fresh=evidence(native,cross(),DIR/"cross.jsonl")
        attach(fresh,DIR/"cross_negative.jsonl")
    assert (len(dev),len(old),len(fresh))==(700,105,48)
    if mode=="recovery":
        train(dev,cpp(scorer,dev),models)
        names=("E24","E25","E26")
    else:
        names=("E27","E28","E29")
        extra=json.loads((DIR/"multi_negative.json").read_text())["scores"]
        for r in old+fresh:
            if r["id"] in extra:
                r["sample"]["extra"]=extra[r["id"]]
        base=dict(models["E22_agree"])
        for field in ("oof_f1","oof_tp","oof_fp"):
            base.pop(field,None)
        models["E27"]=dict(base,filter="soft",tolerance=.02)
        models["E28"]=dict(base,filter="joint",classifier=models["E24"]["classifier"],
                           cutoff=models["E24"]["cutoff"])
        models["E29"]=dict(base,filter="multi")
    path=DIR/f"{mode}_models.json"
    path.write_text(json.dumps(models,indent=2)+"\n")
    rows=old+fresh
    records=evaluate_models(rows,scorer,path,models)
    with (DIR/f"{prior}_predictions.csv").open() as stream:
        assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in names]
    audit=[]
    for r,f in zip(rows,cpp(scorer,rows),strict=True):
        for name in names:
            assert r["E18"][0]<=r[name][0]<=r["E22_agree"][0]
        if mode=="filters":
            assert r["E25"][0]<=r["E27"][0]
            assert r["E28"][0]==r["E24"][0] & r["E25"][0]
            assert r["E29"][0]<=r["E25"][0]
        for key in sorted(r["E22_agree"][0]-r["E18"][0]):
            x=np.array(f["features"][f["keys"].index(key)])
            audit.append(dict(id=r["id"],key=key,correct=int(key in r["target"]),
                              probability=predict(x,models["E24"]["classifier"]),
                              residual=x[22],compatible=x[6],
                              **{name:int(key in r[name][0]) for name in names}))
            if mode=="filters":
                audit[-1].update(multi_residual=x[0]-max(x[21],*r["sample"]["extra"][key]),
                                 E25=int(key in r["E25"][0]))
    summary=[]
    for group,sub in [("combined",old),("E20",fresh)]:
        for name in ["E0",*models]:
            m=metrics(sub,[r[name] for r in sub])
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),**m))
            if name in names: print(group,name,m["primary"],m["precision"],m["recall"],m["micro_f1"],m["fp"],m["fn"])
    save(f"{mode}_candidates.csv",audit)
    save(f"{mode}_predictions.csv",records)
    save(f"{mode}_summary.csv",summary)


if __name__=="__main__":
    main(*sys.argv[1:])
