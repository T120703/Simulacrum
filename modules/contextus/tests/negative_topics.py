"""Fit residual thresholds and mine hard negatives on the frozen 700 cases."""
import json
from pathlib import Path
import re
import sys
from tempfile import TemporaryDirectory
from memoria_scores import CACHE, CASES, worker
from native_config import OUT, EXAMPLES, TOPICS
from native_natural import recognize, write
from residual_memoria import FROZEN_RESIDUAL, FROZEN, negative_config

SETTINGS = OUT/"negative_topics.json"


def fit(data, default):
    pos = sum(x["correct"] for x in data)
    neg = len(data)-pos
    def rank(t):
        kept = [x for x in data if x["score"] > 0 and x["score"] >= t]
        tp = sum(x["correct"] for x in kept)
        fp = len(kept)-tp
        return 2*tp/(pos+len(kept)) if pos+len(kept) else 0, -fp, -abs(t-default)
    supported = min(pos,neg) >= 5
    best = max((i/1000 for i in range(1001)), key=rank) if supported else default
    return dict(positive=pos,negative=neg,supported=supported,threshold=best,
                default_f1=rank(default)[0], fitted_f1=rank(best)[0])


def run(binary):
    params = json.loads(FROZEN.read_text())["parameters"]
    default = json.loads(FROZEN_RESIDUAL.read_text())["selected"]["threshold"]
    rows = json.loads(CASES.read_text())
    assert len(rows)==700
    data = []
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"cfg.json"
        path.write_text(json.dumps(negative_config(params,0.0)))
        with worker(binary,path) as native:
            for r, raw in zip(rows,map(json.loads,CACHE.read_text().splitlines()),strict=True):
                assert r["id"] == raw["id"]
                r["clean"] = re.sub(r"[*_`#]+","",r["text"].casefold()).strip()
                r["whole"] = raw["whole"]
                def call(engine,text,state):
                    if engine=="whole":
                        return [raw["whole"]]
                    if engine=="clauses":
                        return raw["units"]
                    return native(engine,text,state)
                pred,_ = recognize(call,r,{},("selective_both",))
                proposed = pred["selective_both"][0]
                if proposed:
                    scores, = native("whole",r["clean"],{})
                    for p in sorted(proposed):
                        data.append(dict(id=r["id"],pair=p,correct=int(p in r["pairs"]),score=scores.get(p,0)))
                if r["id"]%100==0:
                    print(r["id"],flush=True)
    unknown = [r for r in rows if not r["pairs"] and r["label"]=="other"]
    hard = {}
    for k in EXAMPLES:
        r = max(unknown,key=lambda x:x["whole"].get(k,0))
        hard[k] = dict(id=r["id"],text=r["text"],score=r["whole"][k])
    topics = {t:fit([x for x in data if x["pair"].endswith("_"+t)],default) for t in TOPICS}
    write("negative_topic_candidates.csv",data)
    SETTINGS.write_text(json.dumps(dict(default=default,hard=hard,topics=topics),ensure_ascii=False,indent=2)+"\n")
    print(topics)


if __name__=="__main__":
    run(sys.argv[1])
