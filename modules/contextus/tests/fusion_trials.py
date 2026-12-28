"""Independent fusion trials. Only development labels enter fitting and selection."""
import csv
import json
import sys
import numpy as np
from evidence_fusion import (CACHE, DIR, NAMES, OUT, cpp, evaluation, evidence,
                             fit, metrics, predict, save, training, worker)


def ranker(x,y):
    # Rank each true key above each false key. A zero-vector outside option
    # participates on every utterance, including those with no true keys.
    a=np.concatenate([x,np.ones((*y.shape,1))],axis=-1)
    row,pos,neg=np.where(y[:,:,None] & ~y[:,None,:])
    diffs=np.vstack([a[row,pos]-a[row,neg],a[y],-a[~y]])
    m=fit(np.vstack([diffs,-diffs]),np.repeat([1.,0.],len(diffs)))
    assert abs(m["bias"])<1e-8
    m["bias"]=m["weights"].pop()
    return m


NEXT=("E9a","E9b","E10","E11")


def compose(a,t):
    return np.stack([t,a,t*a],axis=-1)


def score_heads(x,z,m):
    a=predict(x[...,:len(m["weights"])],m)
    if "topic_model" not in m:
        return a
    topic=m["topic_model"]
    t=predict(z[...,:len(topic["weights"])],topic)
    if "composition" in m:
        return predict(compose(a,t),m["composition"])
    if "gate" in m:
        gate=m["gate"]
        base=score_heads(x,z,gate)
        return np.where(abs(base-gate["center"])<=gate["width"],a*t,base)
    return a*t


CALIBRATED=("E15","E16","E17")
VARIANTS=("E12","E13","E14",*CALIBRATED)


def constrained_thresholds(keys,p,y,global_threshold):
    """For each attainable TP count keep the least FP across processed topics."""
    baseline=p>=global_threshold
    floor=int((baseline & y).sum())
    ceiling=int((baseline & ~y).sum())
    states={0:(0,0,())}
    topics=sorted(set(keys.ravel()))
    for topic in topics:
        idx=keys==topic
        options=set()
        for i in range(1,100):
            keep=p[idx]>=i/100
            options.add((int((keep & y[idx]).sum()),int((keep & ~y[idx]).sum()),i))
        updated={}
        for tp,(fp,dist,thresholds) in states.items():
            for a,b,i in options:
                if fp+b>ceiling:
                    continue
                candidate=(fp+b,dist+abs(i-round(100*global_threshold)),thresholds+(i,))
                if tp+a not in updated or candidate<updated[tp+a]:
                    updated[tp+a]=candidate
        states=updated
    positives=int(y.sum())
    def objective(tp):
        fp,dist,_=states[tp]
        return 2*tp/(positives+tp+fp),-fp,-dist
    best=max((tp for tp in states if tp>=floor),key=objective)
    return dict(zip(topics,[i/100 for i in states[best][2]]))



def train_variant(name,rows,features,calibrator=None):
    negative=name in ("Negative","E6","E8",*NEXT,"E13","E14",*CALIBRATED)
    factorized=name in ("E4","E6","E7","E8",*NEXT,*VARIANTS)
    folds=np.array([r["fold"] for r in rows])
    x=np.array([f["features"] for f in features])[:,:,:23 if negative else 21]
    z=np.array([f["topic"] for f in features])[:,:,:13 if negative else 11]
    y=np.array([[k in r["target"] for k in f["keys"]] for r,f in zip(rows,features,strict=True)])
    topics=[{k.split("_")[1] for k in r["target"]} for r in rows]
    t=np.array([[k.split("_")[1] in ts for k in f["keys"]] for ts,f in zip(topics,features)])
    # One row per topic, regardless of which act ranks higher.
    unique=np.array([[k.startswith("ask_") for k in f["keys"]] for f in features])

    if name in ("E7","E8",*NEXT,*VARIANTS):
        # Align the ask/give alternatives for each topic before ranking.
        order=np.array([sorted(range(len(f["keys"])),
                       key=lambda i:f["keys"][i].split("_")[::-1]) for f in features])
        paired=x[np.arange(len(rows))[:,None],order].reshape(len(rows),-1,2,x.shape[-1])
        paired_topics=z[np.arange(len(rows))[:,None],order[:,::2]]
        labels=np.take_along_axis(y,order,axis=1).reshape(len(rows),-1,2)
        active=np.take_along_axis(t,order,axis=1)[:,::2]
        assert np.array_equal(labels.any(axis=2),active)

    def heads(mask,negative_features=True):
        use=mask[:,None] & active
        topics_x=paired_topics[mask,:,:13 if negative_features else 11]
        acts_x=paired[use][...,:23 if negative_features else 21]
        if name in ("E9a",*VARIANTS):
            topic=fit(topics_x.reshape(-1,topics_x.shape[-1]),active[mask].ravel())
        else:
            topic=ranker(topics_x,active[mask])
        if name=="E9b":
            act=fit(acts_x.reshape(-1,23),labels[use].ravel())
        else:
            act=ranker(acts_x,labels[use])
        return dict(**act,topic_model=topic)

    def learn(mask):
        if factorized:
            if name in ("E7","E8",*NEXT,*VARIANTS):
                m=heads(mask)
                if name=="E10":
                    m["gate"]=dict(**heads(mask,False),center=.5,width=.2)
                if name=="E11":
                    # Cross-fit the meta-model strictly inside each outer training split.
                    stack=np.zeros((*y.shape,3))
                    for fold in np.unique(folds[mask]):
                        hold=mask & (folds==fold)
                        inner=heads(mask & ~hold)
                        stack[hold]=compose(predict(x[hold],inner),predict(z[hold],inner["topic_model"]))
                    m["composition"]=fit(stack[mask].reshape(-1,3),y[mask].ravel())
                return m
            valid=mask[:,None] & t
            idx=mask[:,None] & unique
            return dict(**fit(x[valid],y[valid]),topic_model=fit(z[idx],t[idx]))
        if name=="E5":
            return ranker(x[mask],y[mask])
        return fit(x[mask].reshape(-1,x.shape[-1]),y[mask].ravel())

    p=np.zeros(y.shape)
    for fold in np.unique(folds):
        test=folds==fold
        model=learn(~test)
        p[test]=score_heads(x[test],z[test],model)

    def objective(k,b):
        keep=p[:,:k]>=b
        tp=(keep & y[:,:k]).sum()
        return 2*tp/(keep.sum()+y.sum()),tp-keep.sum(),-k,b
    f1,_,negk,b=max(objective(k,i/100) for k in (1,3,5) for i in range(1,100))
    model=learn(np.ones(len(rows),bool))
    model.update(features=(NAMES+["negative","residual"])[:x.shape[2]],
                 k=-negk,accept=b,review=b,oof_f1=f1)
    if name=="E9a":
        accepted=p[:,:-negk]>=b
        model["oof_tp"]=int((accepted & y[:,:-negk]).sum())
        model["oof_fp"]=int(accepted.sum()-model["oof_tp"])
    if name in ("E13",*CALIBRATED):
        k=model["k"]
        keys=np.array([[key.split("_")[1] for key in f["keys"]] for f in features])
        if name=="E17":
            keys=np.array([f["keys"] for f in features])
            model["per_pair"]=True
        model["thresholds"]={}
        if name=="E16":
            model["thresholds"]=constrained_thresholds(keys[:,:k],p[:,:k],y[:,:k],b)
        kept=np.zeros_like(y)
        for topic in np.unique(keys):
            idx=keys==topic
            def local(threshold):
                accept=idx[:,:k] & (p[:,:k]>=threshold)
                tp=(accept & y[:,:k]).sum()
                return 2*tp/(accept.sum()+(idx & y).sum()),tp-accept.sum(),threshold
            if name!="E16":
                threshold=max(local(i/100) for i in range(1,100))[2]
                model["thresholds"][topic]=(threshold+b)/2 if name=="E15" else threshold
            threshold=model["thresholds"][topic]
            kept[:,:k]|=idx[:,:k] & (p[:,:k]>=threshold)
        model["oof_tp"]=int((kept & y).sum())
        model["oof_fp"]=int((kept & ~y).sum())
        model["oof_f1"]=2*(kept & y).sum()/(kept.sum()+y.sum())
    if name=="E14":
        # Compare the annotated primary only against other true intents.
        primary=np.array([[k==r["label"] for k in f["keys"]] for r,f in zip(rows,features)])
        i,a,b=np.where((primary & y)[:,:,None] & (y & ~primary)[:,None,:])
        diff=x[i,a]-x[i,b]
        model["primary_model"]=fit(np.vstack([diff,-diff]),np.repeat([1.,0.],len(diff)))
        model["primary_pairs"]=len(diff)
    if calibrator is not None:
        return calibrator(model,p,y,rows,features)
    return model


def evaluate_models(rows,scorer,path,models):
    records=[]
    for r,f,o in zip(rows,cpp(scorer,rows),cpp(scorer,rows,path),strict=True):
        assert f["keys"]==o["keys"]
        for name,m in models.items():
            expected=score_heads(np.array(f["features"]),np.array(f["topic"]),m)
            scores=o[name]["scores"]
            np.testing.assert_allclose(scores,expected,atol=1e-9,rtol=0)
            accepted=[k for k,s in zip(o["keys"],o[name]["status"]) if s=="accept"]
            if "thresholds" in m:
                keys=o["keys"][:m["k"]]
                cut=np.array([m["thresholds"][key if m.get("per_pair") else key.split("_")[1]] for key in keys])
                v=expected[:len(keys)]/cut
                keep=v>=1
                if m.get("policy")=="relative":
                    keep=(v>=m["floor"]) & (v>=v.max()*m["ratio"]) & (v.max()-v<=m["gap"])
                elif m.get("policy")=="recover":
                    add=(~keep) & (v>=m["floor"]) & np.array([k in r["E3"][0] & r["E5"][0] for k in keys])
                    if "filter" in m:
                        x=np.array(f["features"])[:len(keys)]
                        if m["filter"] in ("learned","joint","conditional"):
                            prob=predict(x,m["classifier"])
                            for i in np.flatnonzero(add):
                                assert abs(o[name]["gate_scores"][keys[i]]-prob[i])<1e-9
                            if m["filter"]=="conditional":
                                add &= (x[:,22]>0) | ((prob>=m["cutoff"]) & (x[:,22]>-m["tolerance"]))
                            else:
                                add &= prob>=m["cutoff"]
                            if m["filter"]=="joint":
                                add &= x[:,22]>0
                        elif m["filter"]=="soft":
                            add &= x[:,22]>-m["tolerance"]
                        elif m["filter"]=="aggregate":
                            for i in np.flatnonzero(add):
                                vals=[x[i,21],*r["sample"]["extra"][keys[i]]]
                                agg={"mean":np.mean(vals),"median":np.median(vals),
                                     "weighted":np.average(vals,weights=[2,1,1])}
                                add[i]=x[i,0]>agg[m["method"]]
                        elif m["filter"]=="multi":
                            for i in np.flatnonzero(add):
                                add[i]=x[i,0]>max(x[i,21],*r["sample"]["extra"][keys[i]])
                        elif m["filter"]=="negative":
                            add &= x[:,22]>0
                        elif m["filter"]=="clause":
                            add &= x[:,6]>0
                    keep|=add
                assert accepted==[key for key,ok in zip(keys,keep) if ok]
            if name=="E14":
                assert set(accepted)==r["E9a"][0]
                scores=o[name]["primary_scores"]
                np.testing.assert_allclose(scores,predict(np.array(f["features"]),m["primary_model"]),
                                           atol=1e-9,rtol=0)
            r[name]=(set(accepted),max(accepted,key=lambda k:scores[o["keys"].index(k)],default="other"))
        for name in ["E0",*models]:
            pairs,primary=r[name]
            records.append(dict(id=r["id"],model=name,primary=primary,pairs=" ".join(sorted(pairs)),
                                expected=r["label"],target=" ".join(sorted(r["target"]))))
    return records


def main(binary,scorer,mode="trial"):
    if mode not in ("trial","combo","next","variants","calibration"):
        raise ValueError(mode)
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        dev=evidence(native,training(),CACHE)
        rows=evidence(native,evaluation(),DIR/"eval.jsonl")
    assert (len(dev),len(rows))==(700,105)
    names=["E4","E5","Negative"]
    if mode!="trial":
        names.extend(["E6","E7","E8"])
    if mode in ("next","variants","calibration"):
        names.extend(NEXT)
    if mode in ("variants","calibration"):
        names.extend(VARIANTS[:3] if mode=="variants" else VARIANTS)
    neg=DIR/"negative.jsonl"
    for r,line in zip(dev+rows,neg.read_text().splitlines(),strict=True):
        data=json.loads(line)
        assert r["id"]==data["id"]
        r["sample"]["negative"]=data["scores"]
    features=cpp(scorer,dev)
    models={"E3":json.loads((DIR/"models.json").read_text())["E3"]}
    for name in names:
        models[name]=train_variant(name,dev,features)
    path=DIR/f"{mode}_models.json"
    path.write_text(json.dumps(models,indent=2)+"\n")
    records=evaluate_models(rows,scorer,path,models)
    with (DIR/"summary.csv").open() as stream:
        ref={(a["group"],a["model"]):a for a in csv.DictReader(stream)}
    summary=[]
    for group,sub in [("regression",rows[:81]),("new",rows[81:]),("combined",rows)]:
        for name in ["E0",*models]:
            m=metrics(sub,[r[name] for r in sub])
            if (group,name) in ref:
                assert all(int(ref[group,name][k])==m[k] for k in ("primary","tp","fp","fn"))
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),**m))
            print(group,name,m["primary"],m["tp"],m["fp"],m["fn"],round(m["micro_f1"],4))
    if mode=="combo":
        with (DIR/"trial_predictions.csv").open() as stream:
            assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in ("E6","E7","E8")]
        base={r["id"]:r for r in records if r["model"]=="E4"}
        changes=[]
        for r in records:
            if r["model"]!="E8":
                continue
            old=base[r["id"]]
            if any(old[k]!=r[k] for k in ("primary","pairs")):
                changes.append(dict(r,E4_primary=old["primary"],E4_pairs=old["pairs"]))
        if changes:
            save("combo_changes.csv",changes)
    if mode=="next":
        with (DIR/"combo_predictions.csv").open() as stream:
            assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in NEXT]
    if mode=="variants":
        with (DIR/"next_predictions.csv").open() as stream:
            assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in VARIANTS]
    if mode=="calibration":
        with (DIR/"variants_predictions.csv").open() as stream:
            assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in CALIBRATED]
        assert models["E16"]["oof_tp"]>=models["E9a"]["oof_tp"]
        assert models["E16"]["oof_fp"]<=models["E9a"]["oof_fp"]
        for name in CALIBRATED:
            for field in ("weights","bias","topic_model","k"):
                assert models[name][field]==models["E9a"][field]
    save(f"{mode}_predictions.csv",records)
    save(f"{mode}_summary.csv",summary)


if __name__=="__main__":
    main(*sys.argv[1:])
