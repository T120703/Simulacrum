"""Grouped offline training and verification of the C++17 shared candidate scorer."""
import csv,json,sys,subprocess,re,resource
import numpy as np
from fusion_data import DIR,OUT,CASES,evaluation
from natural import read
from memoria_scores import CACHE, worker
from native_config import EXAMPLES
from native_natural import recognize
from evaluate700 import metrics

NAMES="similarity margin opposite_gap reciprocal_rank peak topic compatible cue block statement ask baseline pending focus input similarity_baseline topic_cue block_topic peak_compatible pending_cue margin_baseline".split()


def save(name,rows):
    with (DIR/name).open("w",newline="") as f:
        w=csv.DictWriter(f,fieldnames=list(rows[0]),lineterminator="\n")
        w.writeheader()
        w.writerows(rows)


def training():
    for r in json.loads(CASES.read_text()):
        r.update(clean=re.sub(r"[*_`#]+","",r["text"].casefold()).strip(),target=set(r["pairs"]))
        yield r, not (r["origin"]=="legacy_llm" and r["source"]<=32), True


def evidence(native,events,path):
    rows=[]
    for (r,reset,scored),raw in zip(events,map(json.loads,path.read_text().splitlines()),strict=True):
        assert r["id"]==raw["id"] and set(EXAMPLES)<=raw["whole"].keys()
        if reset:
            memory={}
        def call(engine,text,state):
            if engine=="whole": return [raw["whole"]]
            if engine=="clauses": return raw["units"]
            return native(engine,text,state)
        sample=dict(whole=raw["whole"],units=raw["units"],keys=list(EXAMPLES),phase=r["phase"],**memory)
        base,_=recognize(call,r,memory,("dialogue_state",))
        if scored:
            r["E0"]=base["dialogue_state"]
            sample["baseline"]=sorted(r["E0"][0])
            rows.append(dict(r,sample=sample))
    return rows


def cpp(binary,rows,model=None):
    args=[binary]+([str(model)] if model else [])
    raw="".join(json.dumps(r["sample"])+"\n" for r in rows)
    proc=subprocess.run(args,input=raw,text=True,stdout=subprocess.PIPE,check=True)
    return list(map(json.loads,proc.stdout.splitlines()))


def fit(x,y):
    mu=x.mean(0)
    std=x.std(0)
    std[std<1e-9]=1
    a=np.column_stack([np.ones(len(x)),(x-mu)/std])
    w=np.zeros(a.shape[1])
    penalty=np.eye(len(w))
    penalty[0,0]=0
    for _ in range(60):
        p=1/(1+np.exp(-np.clip(a@w,-60,60)))
        delta=np.linalg.solve(a.T@(a*(p*(1-p))[:,None])+penalty,a.T@(p-y)+penalty@w)
        w-=delta
        if np.max(abs(delta))<1e-7: break
    else: raise ValueError("no convergence")
    coef=w[1:]/std
    return dict(weights=coef.tolist(),bias=float(w[0]-mu@coef))


def predict(x,m):
    return 1/(1+np.exp(-np.clip(x@np.array(m["weights"])+m["bias"],-60,60)))


def train(rows,features):
    models={}
    folds=np.array([r["fold"] for r in rows])
    X=np.array([r["features"] for r in features])
    Y=np.array([[k in r["target"] for k in f["keys"]] for r,f in zip(rows,features)],float)
    for name,n in (("E2",15),("E3",21)):
        x=X[:,:,:n]
        p=np.zeros_like(Y)
        for fold in np.unique(folds):
            test=folds==fold
            model=fit(x[~test].reshape(-1,n),Y[~test].ravel())
            p[test]=predict(x[test],model)
        def rank(k,t):
            accepted=p[:,:k]>=t
            tp=(Y[:,:k]*accepted).sum()
            return (2*tp/(accepted.sum()+Y.sum()),tp-accepted.sum(),-k,t)
        _,_,negk,t=max(rank(k,i/100) for k in (1,3,5) for i in range(1,100))
        k=-negk
        review=max(i/100 for i in range(round(t*100)+1)
                   if (Y[:,:k]*(p[:,:k]>=i/100)).sum()>=.95*Y[:,:k].sum())
        models[name]=dict(**fit(x.reshape(-1,n),Y.ravel()),features=NAMES[:n],k=k,accept=t,review=review)
    return models


def main(binary,scorer):
    path=DIR/"models.json"
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        dev=evidence(native,training(),CACHE)
        assert len(dev)==700
        features=cpp(scorer,dev)
        models=train(dev,features)
        path.write_text(json.dumps(models,indent=2)+"\n")
        rows=evidence(native,evaluation(),DIR/"eval.jsonl")
    ref={r["id"]:r for r in read("natural/native/memoria_calibrated_predictions.csv") if r["method"]=="dialogue_state"}
    assert len(rows)==105
    check=cpp(scorer,rows)
    results=cpp(scorer,rows,path)
    records,recall,summary=[],[],[]
    for r,f,o in zip(rows,check,results,strict=True):
        if r["id"] in ref:
            b=ref[r["id"]]
            assert r["E0"]==(set(b["pairs"].split()),b["primary"])
        r["keys"]=o["keys"]
        r["out"]=o
        for name,m in models.items():
            scores=o[name]["scores"]
            assert np.allclose(scores,predict(np.array(f["features"])[:,:len(m["weights"])],m),atol=1e-9,rtol=0)
            accepted=[k for k,s in zip(o["keys"],o[name]["status"]) if s=="accept"]
            r[name]=(set(accepted),max(accepted,key=lambda k:scores[o["keys"].index(k)],default="other"))
            for k,s,status in zip(o["keys"],scores,o[name]["status"]):
                records.append(dict(id=r["id"],model=name,key=k,score=s,status=status,correct=int(k in r["target"])))
    for group,sub in [("development",dev),("regression",rows[:81]),("new",rows[81:])]:
        if group=="development":
            for r,f in zip(sub,features):r["keys"]=f["keys"]
        known=[r for r in sub if r["target"]]
        labeled=[r for r in sub if r["label"]!="other"]
        for k in (1,2,3,5,8):
            recall.append(dict(group=group,k=k,primary=sum(r["label"] in r["keys"][:k] for r in labeled)/len(labeled),
                pairs=sum(len(r["target"].intersection(r["keys"][:k])) for r in known)/sum(len(r["target"]) for r in known)))
        if group=="development": continue
        for name in ("E0","E2","E3"):
            m=metrics(sub,[r[name] for r in sub])
            other=[r for r in sub if not r["target"]]
            ece=review=None
            if name!="E0":
                k=models[name]["k"]
                data=[(p,int(c in r["target"])) for r in sub for c,p in zip(r["keys"][:k],r["out"][name]["scores"])]
                ece=sum(abs(sum(p-y for p,y in data if min(9,int(p*10))==i)) for i in range(10))/len(data)
                review=sum("uncertain" in r["out"][name]["status"] for r in sub)/len(sub)
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),
                rejection=sum(not r[name][0] for r in other)/len(other),ece=ece,review=review,**m))
    save("recall.csv",recall)
    save("summary.csv",summary)
    save("predictions.csv",records)
    print("Median shared C++ time us",np.median([o["us"] for o in results]))
    print("max child RSS KiB including worker",resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss)


if __name__=="__main__":
    main(*sys.argv[1:])
