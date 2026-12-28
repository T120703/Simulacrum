"""Evaluate frozen, newly authored conversation examples with prior policies."""
import csv
import json
import re
import sys
from ablation700 import OUT, cache, clauses, classify_extensions, metrics, worker
from selective700 import eligible, selective_open
from score_unknown_multi import classify as prior_decision

folder = OUT.parent / "natural_eval"

def run():
    with (folder / "cases.tsv").open() as f:
        rows = [dict(id=i, label=label, text=text, phase="input",
                     pairs=[] if label=="other" else label.split())
                for i,(label,text) in enumerate(csv.reader(f, delimiter="\t"),1)]
    for r in rows:
        if " " in r["label"]:
            r["pairs"] = r["label"].split()
            r["label"] = r["pairs"][-1]
        r["target"] = set(r["pairs"])
    scores = cache()
    path = folder / "scores.jsonl"
    if path.exists():
        scores.update({x["text"]:x["scores"] for x in map(json.loads,path.read_text().splitlines())})
    needed = sorted({s for r in rows for s in [re.sub(r"[*_`#]+","",r["text"].casefold()).strip(),
                    *(s for s,_ in clauses(r))]} - scores.keys())
    if needed:
        if len(sys.argv)<2:
            raise ValueError(f"{len(needed)} missing embeddings; supply benchmark binary")
        with worker(sys.argv[1],"resolved") as embed, path.open("a") as f:
            for s in needed:
                scores[s] = embed(s)
                print(json.dumps(dict(text=s,scores=scores[s]),ensure_ascii=False),file=f)
    thresholds = [float(x["threshold"]) for x in csv.DictReader(
        (OUT/"combination_predictions.csv").open()) if x["method"]=="implicit" and int(x["id"])<=6]
    threshold = sorted(thresholds)[2]
    results = {}
    records = []
    for r in rows:
        r["confidence"]=max(scores[re.sub(r"[*_`#]+","",r["text"].casefold()).strip()].values())
        values = {k:int(v*1e6) for k,v in scores[re.sub(r"[*_`#]+","",r["text"].casefold()).strip()].items()}
        r["prior"] = prior_decision(r["text"],r["phase"],values)["combined"]
        r["static"], r["decisions"] = set(), []
        base = classify_extensions(r,scores,implicit=True)
        full = classify_extensions(r,scores,implicit=True,semantic=True)
        sel = classify_extensions(r,scores,implicit=True,semantic=True,allowed=set(eligible(r)))
        def reject(p):
            return (set(),"other") if r["confidence"]<threshold else p
        methods = dict(implicit=base, full_combined=reject(full), open_set=reject(base),
                       selective_semantic=sel, selective_open=selective_open(r,base,scores,threshold),
                       selective_both=selective_open(r,sel,scores,threshold,set(eligible(r))))
        for name,pred in methods.items():
            results.setdefault(name,[]).append(pred)
            records.append(dict(id=r["id"],method=name,label=r["label"],primary=pred[1],
                                gold=" ".join(r["pairs"]),pairs=" ".join(sorted(pred[0]))))
    summary = [dict(method=name,**metrics(rows,preds)) for name,preds in results.items()]
    for filename,data in [("predictions.csv",records),("metrics.csv",summary)]:
        with (folder/filename).open("w") as f:
            w=csv.DictWriter(f,fieldnames=list(data[0])); w.writeheader(); w.writerows(data)
    for x in summary: print(x)
    print("threshold",threshold,"cases",len(rows))

if __name__ == "__main__": run()
