"""Independent transfer trials, with all policy selection confined to development."""
import csv
import json
import sys
import numpy as np
from fusion_cross import cross
from fusion_stability import attach
from fusion_trials import (DIR, OUT, CACHE, training, evaluation, worker, evidence, cpp,
                           metrics, save, train_variant, evaluate_models)


def train(dev,features,models):
    def oof(base,p,y,rows,f):
        return p,y
    p,y=train_variant("E9a",dev,features,oof)
    base=models["E18"]
    k=base["k"]
    cut=np.array([[base["thresholds"][key] for key in f["keys"][:k]] for f in features])
    v=p[:,:k]/cut
    best=v.max(axis=1,keepdims=True)
    support=np.ones(v.shape,bool)
    for name in ("E3","E5"):
        scores,_=train_variant(name,dev,features,oof)
        assert models[name]["k"]==k
        support &= scores[:,:k]>=models[name]["accept"]

    def objective(mask):
        tp=int((mask & y[:,:k]).sum())
        fp=int(mask.sum()-tp)
        return float(2*tp/(mask.sum()+y.sum())),-fp,tp

    def relative(floor,ratio,gap):
        return objective((v>=floor) & (v>=best*ratio) & (best-v<=gap))
    def recover(floor):
        return objective((v>=1) | ((v>=floor) & support))
    # Relative calibration replaces the acceptance rule. Recovery only adds candidates.
    a,f,r,g=max((relative(i/100,j/100,h/10),i/100,j/100,h/10)
                for i in range(40,121,5) for j in range(10,91,5) for h in range(2,41,2))
    b,t=max((recover(i/100),i/100) for i in range(0,101))
    # Diagnostic: require at least one extra acceptance on development.
    baseline=recover(1)
    active,u=max((recover(i/100),i/100) for i in range(100) if recover(i/100)!=baseline)
    def policy(score,**kw):
        return dict(base,**kw,oof_f1=score[0],oof_fp=-score[1],oof_tp=score[2])
    models["E21"]=policy(a,policy="relative",floor=f,ratio=r,gap=g)
    models["E22"]=policy(b,policy="recover",floor=t)

    models["E22_active"]=policy(active,policy="recover",floor=u)
    models["E22_agree"]=policy(recover(0),policy="recover",floor=0)

    # E23 drops absolute similarities, literal topic cues and E0 decisions.
    # Zero columns have zero fitted weights, so the native feature order stays intact.
    x=np.array([f["features"] for f in features])
    z=np.array([f["topic"] for f in features])
    drop_x=[0,4,5,6,11,15,16,17,18,20,21]
    drop_z=[0,3,4,7,11]
    x[:,:,drop_x]=0
    z[:,:,drop_z]=0
    masked=[dict(f,features=a,topic=b) for f,a,b in zip(features,x,z,strict=True)]
    m=train_variant("E9a",dev,masked)
    for head,cols in [(m,drop_x),(m["topic_model"],drop_z)]:
        assert not np.any(np.array(head["weights"])[cols])
        head["masked_indices"]=cols
    models["E23"]=m


def main(binary,scorer):
    models=json.loads((DIR/"stability_models.json").read_text())
    with worker(binary,OUT/"memoria_calibrated_definitions.json") as native:
        dev=evidence(native,training(),CACHE)
        old=evidence(native,evaluation(),DIR/"eval.jsonl")
        attach(dev+old,DIR/"negative.jsonl")
        fresh=evidence(native,cross(),DIR/"cross.jsonl")
        attach(fresh,DIR/"cross_negative.jsonl")
    assert (len(dev),len(old),len(fresh))==(700,105,48)
    train(dev,cpp(scorer,dev),models)
    path=DIR/"transfer_models.json"
    path.write_text(json.dumps(models,indent=2)+"\n")
    records=evaluate_models(old+fresh,scorer,path,models)
    with (DIR/"stability_predictions.csv").open() as stream:
        assert list(csv.DictReader(stream))==[r for r in records if r["model"] not in ("E21","E22","E22_active","E22_agree","E23")]
    summary=[]
    for group,sub in [("combined",old),("E20",fresh)]:
        for name in ["E0",*models]:
            m=metrics(sub,[r[name] for r in sub])
            summary.append(dict(group=group,model=name,accuracy=m["primary"]/len(sub),**m))
    save("transfer_predictions.csv",records)
    save("transfer_summary.csv",summary)


if __name__=="__main__":
    main(*sys.argv[1:])
