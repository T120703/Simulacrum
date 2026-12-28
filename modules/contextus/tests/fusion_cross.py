"""Frozen E20 evaluation data and native Memoria retrieval."""
import json
import sys
from evidence_fusion import training, evaluation, DIR, OUT, worker
from natural import key
from fusion_negative import collect
from native_config import EXAMPLES


def cross():
    seen={key(r["clean"]) for events in (training(),evaluation()) for r,_,_ in events}
    for d,block in enumerate((DIR/"cross.txt").read_text().strip().split("\n\n")):
        for i,line in enumerate(block.splitlines()):
            tags,text=line.split("|")
            assert key(text) not in seen
            seen.add(key(text))
            target=set(tags.split())-{"other"}
            assert target<=EXAMPLES.keys()
            yield dict(id=f"X{d+1}.{i+1}",clean=text.casefold(),label=tags.split()[0],
                       target=target,source="cross",phase=("input","output")[i%2]),i==0,True


if __name__=="__main__":
    events=list(cross())
    assert len(events)==48
    with worker(sys.argv[1],OUT/"memoria_calibrated_definitions.json") as call,(DIR/"cross.jsonl").open("w") as f:
        for r,_,_ in events:
            text=r["clean"]
            whole,=call("whole",text,{})
            units=call("clauses",text,{} if set(whole)&{"code","lead","time","place"} else {"no_topic":"1"})
            print(json.dumps(dict(id=r["id"],whole=whole,units=units)),file=f,flush=True)
    collect(sys.argv[1],events)
