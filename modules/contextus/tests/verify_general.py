"""Recompute primary and pair metrics from saved predictions and audit recovery."""
import csv
from math import isclose
from fusion_data import DIR


def read(name):
    with (DIR/name).open() as stream:
        return list(csv.DictReader(stream))


def verify(prefix):
    records=read(prefix+"_general_predictions.csv")
    summaries=read(prefix+"_general_summary.csv")
    candidates=read(prefix+"_general_candidates.csv")
    def group(i):
        return "E32" if prefix=="E32" else ("E20" if i.startswith("X") else "combined")
    for r in summaries:
        model=r["model"]
        sub=[a for a in records if a["model"]==model and group(a["id"])==r["group"]]
        n=int(r["n"])
        assert len(sub)==len({a["id"] for a in sub})==n
        gold={(a["id"],k) for a in sub for k in a["target"].split()}
        pred={(a["id"],k) for a in sub for k in a["pairs"].split()}
        primary=sum(a["primary"]==a["expected"] for a in sub)
        tp=len(pred & gold)
        counts=dict(primary=primary,tp=tp,fp=len(pred-gold),fn=len(gold-pred))
        assert all(int(r[k])==v for k,v in counts.items())
        values=dict(accuracy=primary/n,precision=tp/len(pred),recall=tp/len(gold),
                    micro_f1=2*tp/(len(gold)+len(pred)))
        assert all(isclose(float(r[k]),v) for k,v in values.items())
        if model in ("E18","E22_agree","E25","E30","E31_median","E31_mean","E31_weighted"):
            print(r["group"],model,*(f"{v*100:.2f}" for v in values.values()),counts["fp"],counts["fn"])
        if model in candidates[0]:
            base={(a["id"],k) for a in records if a["model"]=="E18" and group(a["id"])==r["group"]
                  for k in a["pairs"].split()}
            added={(a["id"],a["key"]) for a in candidates if group(a["id"])==r["group"] and int(a[model])}
            assert pred==base|added
    print(len(records),"predictions",len(candidates),"proposals")


if __name__=="__main__":
    import sys
    for prefix in sys.argv[1:]:
        verify(prefix)
