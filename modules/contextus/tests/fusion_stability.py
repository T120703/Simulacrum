"""E18 and E19 calibration on out-of-fold evidence only, E20 transfer test."""
import csv
import json
import sys
import numpy as np
from fusion_cross import cross
from fusion_trials import (DIR, OUT, CACHE, training, evaluation, worker, evidence, cpp,
                           metrics, save, train_variant, evaluate_models)


def calibrate(base,p,y,rows,features):
    # Resample utterances, keeping the 32 linked exchanges together.
    groups=np.cumsum([not (r["origin"]=="legacy_llm" and r["source"]<=32) for r in rows])-1
    n=int(groups.max()+1)
    rng=np.random.default_rng(19018)
    w=rng.multinomial(n,np.full(n,1/n),size=1000)[:,groups].astype(float)
    grid=np.arange(1,100)/100
    k=base["k"]
    keys=np.array([f["keys"] for f in features])
    topics=np.array([[key.split("_")[1] for key in row] for row in keys])
    stats=[]

    def estimate(label,idx,parent):
        target=(y & idx).sum(1)
        keep=(p[:,:k,None]>=grid) & idx[:,:k,None]
        tp=(keep & y[:,:k,None]).sum(1)
        count=keep.sum(1)
        f=2*tp.sum(0)/(count.sum(0)+target.sum())
        def best(scores):
            return max(range(len(grid)),key=lambda i:(scores[i],tp[:,i].sum()-count[:,i].sum(),i))
        raw=grid[best(f)]
        boot=2*(w@tp)/np.maximum(1,w@count+(w@target)[:,None])
        # Last maximizer gives the highest threshold on a tied plateau.
        opt=grid[98-np.argmax(boot[:,::-1],axis=1)]
        lo,hi=np.quantile(opt,[.025,.975])
        support=int(target.sum())
        weight=support/(support+50)/(1+(opt.std()/.15)**2)
        shrunk=parent+weight*(raw-parent)
        lower=np.quantile(boot,.025,axis=0)
        stable=grid[best(lower)]
        stats.append(dict(label=label,support=support,raw=raw,low=lo,high=hi,
                          weight=weight,E18=shrunk,lower_f1=lower[best(lower)],robust=stable))
        return shrunk,stable

    pairs,robust={},{}
    for topic in np.unique(topics):
        prior,robust[topic]=estimate(topic,topics==topic,base["accept"])
        for act in ("ask","give"):
            key=act+"_"+topic
            pairs[key],_=estimate(key,keys==key,prior)
    save("bootstrap.csv",stats)
    models={}
    for name,thresholds,index in [("E18",pairs,keys),("E19",robust,topics)]:
        cut=np.array([[thresholds[c] for c in row[:k]] for row in index])
        keep=p[:,:k]>=cut
        tp=int((keep & y[:,:k]).sum())
        models[name]=dict(base,thresholds=thresholds,per_pair=name=="E18",oof_tp=tp,
                          oof_fp=int(keep.sum()-tp),oof_f1=2*tp/(keep.sum()+y.sum()))
    return models


def attach(rows,path):
    for r,line in zip(rows,path.read_text().splitlines(),strict=True):
        data=json.loads(line)
        assert data["id"]==r["id"]
        r["sample"]["negative"]=data["scores"]


def main(binary,scorer):
    models=json.loads((DIR/"calibration_models.json").read_text())
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        dev=evidence(native,training(),CACHE)
        old=evidence(native,evaluation(),DIR/"eval.jsonl")
        attach(dev+old,DIR/"negative.jsonl")
        models.update(train_variant("E9a",dev,cpp(scorer,dev),calibrate))
        for name in ("E18","E19"):
            for field in ("weights","bias","topic_model","k"):
                assert models[name][field]==models["E9a"][field]
        path=DIR/"stability_models.json"
        path.write_text(json.dumps(models,indent=2)+"\n")
        fresh=evidence(native,cross(),DIR/"cross.jsonl")
        attach(fresh,DIR/"cross_negative.jsonl")
    assert (len(dev),len(old),len(fresh))==(700,105,48)
    records=evaluate_models(old+fresh,scorer,path,models)
    with (DIR/"calibration_predictions.csv").open() as stream:
        assert list(csv.DictReader(stream))==[r for r in records if not r["id"].startswith("X") and r["model"] not in ("E18","E19")]
    summary=[]
    for group,sub in [("regression",old[:81]),("new",old[81:]),("combined",old),("E20",fresh)]:
        for name in ["E0",*models]:
            m=metrics(sub,[r[name] for r in sub])
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),**m))
    save("stability_predictions.csv",records)
    save("stability_summary.csv",summary)


if __name__=="__main__":
    main(*sys.argv[1:])
