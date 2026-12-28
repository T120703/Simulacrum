"""Intentio v0.1 ablation with three semantic lanes and state validation."""
import csv
import json
import os
import subprocess
import sys
from pathlib import Path
from time import perf_counter
from native_config import OUT, TOPICS, cond, gate, pack, rule
from native_natural import recognize, update_memory
from natural import dataset, metrics, key, read
from context_natural import histories

DIR = OUT.parent/"factors"
PROMPTS = dict(topic="Identify the subject or information category discussed in the utterance.",
               operator="Identify the communicative purpose of the speaker independently of the subject.",
               information="Determine whether information is provided, requested, unknown, uncertain or restricted.")
PROTOTYPES = {
    "topic":dict(code="Kode proyek, ID atau nomor identifikasi proyek.",
                 time="Waktu rapat, jam mulai, tanggal dan jadwal pertemuan.",
                 place="Lokasi rapat, tempat atau ruang pertemuan.",
                 lead="Nama ketua proyek, pemimpin, PIC atau penanggung jawab.",
                 none="Sapaan, terima kasih, percakapan umum dan topik lainnya."),
    "operator":dict(ask="Bertanya. Apa itu? Siapa? Kapan? Di mana?",
                    inform="Memberi informasi atau menyampaikan suatu pernyataan.",
                    request="Meminta bantuan. Tolong carikan dan beri tahu saya.",
                    confirm="Memastikan atau mengonfirmasi. Betul? Iya, benar.",
                    prohibit="Melarang. Jangan lakukan itu."),
    "information":dict(available="Informasi tersedia. Ini jawabannya. Sudah ditentukan.",
                       requested="Informasi diminta. Bisa beri tahu saya?",
                       unknown="Saya tidak tahu. Belum ada informasi. Belum diketahui.",
                       uncertain="Mungkin, belum pasti, saya ragu.",
                       restricted="Informasi rahasia, tidak boleh dibagikan.")
}


def config():
    cfg = json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    gates,packs,records = [],[],[]
    for lane, values in PROTOTYPES.items():
        enrich = {}
        for value, example in values.items():
            name = lane+"_"+value
            records.append(dict(pack_id=lane,key=name,examples=[example]))
            enrich[name] = {lane:value}
        packs.append(pack(lane,enrich=enrich))
        gates.append(gate(0,lane,"semantic",scoring=dict(threshold=0,top_k=1)))
    rules = []
    for t in TOPICS:
        for op,act in (("ask","ask"),("request","ask"),("inform","give"),("confirm","give"),("confirm","ask")):
            prefix = act+"_"+t+"."+op
            base = [cond("topic","eq",t),cond("operator","eq",op)]
            if op=="confirm" and act=="ask":
                base.append(cond("question","exists"))
            if op=="confirm" and act=="give":
                base.append(cond("question","not_exists"))
            rules.append(rule("p1."+prefix,*base))
            info = "requested" if act=="ask" else "available"
            rules.append(rule("p2."+prefix,*base,cond("information","eq",info)))
    packs.append(pack("compose",rules))
    gates.append(gate(1,"compose"))
    cfg.update(instructions=PROMPTS,factors=dict(schema_version=1,cache=dict(semantic_fallback=False),
        preprocess=cfg["clauses"]["preprocess"],packs=packs,gates=gates,records=records))
    return cfg


def holdout(old):
    seen = {key(x["text"]) for x in old+json.loads((OUT.parents[1]/"benchmark700/cases.json").read_text())}
    rows, history = [], []
    for d, block in enumerate((DIR/"holdout.tsv").read_text().strip().split("\n\n")):
        for i,line in enumerate(block.splitlines()):
            *factors,label,text = line.split("\t")
            assert key(text) not in seen
            seen.add(key(text))
            history.append([rows[-1]] if i else [])
            rows.append(dict(id=f"H{d+1}.{i+1}",text=text,clean=text.casefold(),source="holdout",
                             phase="input" if i%2==0 else "output",label=label,
                             target={label}-{"other"},gold_factors=factors))
    return rows,history


def collect(binary):
    rows = dataset()
    extra,h = holdout(rows)
    history = list(histories(rows))+h
    path = DIR/"definitions.json"
    path.write_text(json.dumps(config(),indent=2,ensure_ascii=False)+"\n")
    os.environ["CONTEXTUS_TEST_VECTOR_CACHE"]="1"
    with subprocess.Popen([binary,path,"memoria"],stdin=subprocess.PIPE,stdout=subprocess.PIPE,
                          text=True,bufsize=1) as proc, (DIR/"events.jsonl").open("w") as f:
        def call(engine,text,state):
            nonlocal calls
            print(json.dumps(dict(engine=engine,text=text,state=state,measure=True)),file=proc.stdin,flush=True)
            response=json.loads(proc.stdout.readline())
            calls+=response["calls"]
            return response["units"]
        for row,prev in zip(rows+extra,history,strict=True):
            if not prev or row["source"]=="archive":
                memory={}
            for r in (prev+[row] if row["source"]=="archive" else [row]):
                calls=0
                start=perf_counter()
                base,_=recognize(call,r,memory,("dialogue_state",))
                elapsed=perf_counter()-start
                baseline_calls=calls
                calls=0
                start=perf_counter()
                units=call("factors",r["clean"],{"question":"1"} if "?" in r["clean"] else {})
                duration=perf_counter()-start
                pairs,primary=base["dialogue_state"]
                print(json.dumps(dict(id=r["id"],scored=r is row,source=row["source"],phase=r["phase"],
                                      reset=not prev or (row["source"]=="archive" and r is not row),
                                      base=sorted(pairs),primary=primary,units=units,calls=calls,ms=duration*1000,
                                      baseline_calls=baseline_calls,baseline_ms=elapsed*1000)),file=f,flush=True)
        proc.stdin.close()
        assert proc.wait()==0


if __name__=="__main__":
    collect(sys.argv[1])
