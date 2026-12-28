"""Exact joint threshold search on grouped held-out utterances."""
import csv
import json
from collections import Counter
from itertools import product

from benchmark_conditional import classify, resolve
from calibrate_resolution import GROUPS, GRID, FIXED, bucket, load, predict
from score_clauses import mixed
from dataset700 import OUT, build
from prepare700 import spans
from score_unknown_multi import classify as prior_decision


def metrics(rows, outputs):
    tp = fp = fn = hit = false = miss = correct = exact = 0
    for r, (pairs, primary) in zip(rows, outputs, strict=True):
        gold = r["target"]
        tp += len(pairs & gold)
        fp += len(pairs - gold)
        fn += len(gold - pairs)
        hit += mixed(pairs) and mixed(gold)
        false += mixed(pairs) and not mixed(gold)
        miss += not mixed(pairs) and mixed(gold)
        correct += primary == r["label"]
        exact += pairs == gold
    return dict(n=len(rows), primary=correct, exact=exact, tp=tp, fp=fp, fn=fn,
                precision=tp/(tp+fp) if tp+fp else None, recall=tp/(tp+fn) if tp+fn else None,
                micro_f1=2*tp/(2*tp+fp+fn) if tp+fp+fn else None,
                mixed_tp=hit, mixed_fp=false, mixed_fn=miss)


def prepare():
    cases = json.loads((OUT / "cases.json").read_text())
    if cases != build():
        raise ValueError("Unexpected dataset")
    old = {(r["case"], r["group"]): r for r in load()}
    with (OUT / "scores.jsonl").open() as f:
        vectors = {x["text"]: x["scores"] for x in map(json.loads, f)}
    for r in cases:
        r["target"] = set(r["pairs"])
        if r["fold"] == 0:
            source = old[str(r["source"]), r["phase"]]
            assert source["target"] == r["target"] and source["label"] == r["label"]
            for k in ("decisions", "static", "prior"):
                r[k] = source[k]
            continue
        parts = spans(r)
        scores = {k:int(v*1e6) for k,v in vectors[parts[0]].items()}
        prior = prior_decision(r["text"], r["phase"], scores)["combined"]
        events = []
        def capture(values, a, b):
            events.append((values,a,b))
            return "_omit"
        _, fixed, calls = classify(r["text"], r["phase"], prior, "resolved",
                                   vectors.__getitem__, resolver=capture)
        assert len(calls) == len(parts)-1
        r.update(prior=prior, static=set(fixed.split())-{"_omit"}, decisions=events)
        primary, pairs, _ = classify(r["text"], r["phase"], prior, "resolved", vectors.__getitem__)
        assert predict(r, "global", {}) == (set(pairs.split()), primary)
    return cases


def masks(rows, mode):
    # One bit per (topic, row) in each act. OR merges repeated predictions.
    offset = {t:len(rows)*i for i,t in enumerate(GROUPS["topic"])}
    def bit(i, label):
        return 1 << (offset[label.split("_")[1]] + i)
    base = [0,0]
    gold = [0,0]
    events = {k:[] for k in GROUPS[mode]}
    def add(pair, i, label):
        pair[int(label.startswith("give_"))] |= bit(i,label)
    for i,r in enumerate(rows):
        for label in r["target"]:
            add(gold,i,label)
        for label in r["static"]:
            add(base,i,label)
        for s,a,b in r["decisions"]:
            if a == b:
                add(base,i,a)
            else:
                events[bucket(mode,b)].append((s[b],s[b]-s[a],int(b.startswith("give_")),bit(i,b)))
    options = []
    for group in events.values():
        unique = {}
        for t,m in GRID:
            pair = [0,0]
            for score,gap,act,flag in group:
                pair[act if score>=t/100 and gap>=m/100 else 1-act] |= flag
            unique.setdefault(tuple(pair), ((t,m), (t-70)**2+(m-2)**2))
        options.append([(a,b,p,d) for (a,b),(p,d) in unique.items()])
    return base,gold,options


def search(rows, mode):
    base,gold,opts = masks(rows,mode)
    n = len(rows)
    mask = (1<<n)-1
    def collapse(x):
        x |= x >> (2*n)
        return (x | x >> n) & mask
    mixed_gold = collapse(gold[0]) & collapse(gold[1])
    winners = {}
    for config in product(*opts):
        a,b = base
        distance = 0
        for x,y,_,d in config:
            a |= x
            b |= y
            distance += d
        tp = (a & gold[0]).bit_count() + (b & gold[1]).bit_count()
        fp = a.bit_count()+b.bit_count()-tp
        fn = gold[0].bit_count()+gold[1].bit_count()-tp
        mixed = collapse(a) & collapse(b)
        missed = (mixed_gold & ~mixed).bit_count()
        false = (mixed & ~mixed_gold).bit_count()
        f1 = 2*tp/(2*tp+fp+fn)
        settings = tuple(v[2] for v in config)
        # If perfect mixed recall is infeasible, first minimize missed mixed cases.
        for name,key in (("single",(fp+fn,distance,settings)),
                         ("multi",(missed,-f1,fp,false,distance,settings))):
            if name not in winners or key < winners[name][0]:
                winners[name] = key, settings, (tp,fp,fn,missed,false)
    for name, (_,settings,counts) in winners.items():
        params = dict(zip(GROUPS[mode],settings))
        stats = metrics(rows, [predict(r,mode,params) for r in rows])
        assert counts == tuple(stats[k] for k in ("tp","fp","fn","mixed_fn","mixed_fp"))
        yield name,params,stats


def save(filename, rows):
    with (OUT / filename).open("w") as f:
        w = csv.DictWriter(f,fieldnames=list(rows[0]),lineterminator="\n")
        w.writeheader()
        w.writerows(rows)


def run():
    rows = prepare()
    print("disagreements",Counter(b for r in rows for _,a,b in r["decisions"] if a!=b))
    fits, out = [], []
    for fold in [0,1,2,3,4,5,None]:
        train = [r for r in rows if r["fold"] != fold]
        policies = {"fixed":("global",{"all":FIXED}), "conditional":("global",{"all":(-100,-100)}),
                    "rules":("global",{"all":(200,200)})}
        for mode in GROUPS:
            for name,params,stats in search(train,mode):
                method = name+"_"+mode
                fits.append(dict(held=fold if fold is not None else "full",method=method,
                                 settings_percent=json.dumps(params),**stats))
                policies[method] = mode, params
        print("finished",fold,flush=True)
        for r in rows:
            if r["fold"] != fold:
                continue
            for method,(mode,params) in policies.items():
                pred,primary = predict(r,mode,params)
                out.append(dict(id=r["id"],fold=fold,category=r["category"],phase=r["phase"],
                                method=method,label=r["label"],primary=primary,
                                gold=" ".join(sorted(r["target"])),pairs=" ".join(sorted(pred))))
    save("fits.csv",fits)
    save("predictions.csv",out)
    results = []
    groups = ["all","input","output","legacy","new"]+sorted({r["category"] for r in rows})
    for group in groups:
        for method in policies:
            sub = [p for p in out if p["method"]==method and (group in ("all",p["phase"],p["category"])
                   or group == ("new" if p["fold"] else "legacy"))]
            actual = [rows[p["id"]-1] for p in sub]
            stats = metrics(actual, [(set(p["pairs"].split()),p["primary"]) for p in sub])
            results.append(dict(group=group,method=method,**stats))
            if group=="all":
                assert len(sub)==700
                print(method,*stats.values())
    save("metrics.csv",results)


if __name__ == "__main__":
    run()
