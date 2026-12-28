import json,sys
from native_config import OUT
from natural import dataset,key
from context_natural import histories
from memoria_scores import CASES, worker

DIR=OUT.parent/"fusion"


def evaluation():
    rows=dataset()
    seen={key(r["text"]) for r in rows+json.loads(CASES.read_text())}
    seen.update(key(line.split("\t")[-1]) for line in (DIR.parent/"factors/holdout.tsv").read_text().splitlines())
    for r,h in zip(rows,histories(rows),strict=True):
        if h and r["source"]=="archive":
            yield h[0],True,False
        yield r,not h,True
    for d,block in enumerate((DIR/"new.txt").read_text().strip().split("\n\n")):
        for i,line in enumerate(block.splitlines()):
            tags,text=line.split("|")
            assert key(text) not in seen
            seen.add(key(text))
            yield dict(id=f"N{d+1}.{i+1}",clean=text.casefold(),label=tags.split()[0],
                       target=set(tags.split())-{"other"},source="new",phase=("input","output")[i%2]),i==0,True


if __name__=="__main__":
    with worker(sys.argv[1],OUT/"memoria_calibrated_definitions.json") as call,(DIR/"eval.jsonl").open("w") as f:
        for r,reset,scored in evaluation():
            text=r["clean"]
            whole,=call("whole",text,{})
            units=call("clauses",text,{} if set(whole)&{"code","lead","time","place"} else {"no_topic":"1"})
            print(json.dumps(dict(id=r["id"],whole=whole,units=units)),file=f,flush=True)
