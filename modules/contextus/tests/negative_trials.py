"""Separate early, mined and per-topic negative evidence trials."""
import json
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from negative_topics import SETTINGS
from native_config import EXAMPLES, cond
from residual_memoria import negative_config
from strategy_ablation import (FROZEN, OUT, TOPICS, prepare, collect, ARMS, BASE, test_event,
                               dataset, key, metrics, read, write, worker)
from native_natural import recognize, update_memory

TRIALS = ("early", "hard", "per_topic")


def configure(params, settings, mode):
    config = negative_config(params,settings["default"])
    if mode == "early":
        # Require whole-utterance residual support for every semantic pair.
        # Context-only confirmations and answers still depend on state.
        for engine in ("dialogue","selective"):
            rules = config[engine]["packs"][-1]["triggers"]["derived"]
            for r in rules:
                kind,pair = r["key"].split(".")
                if kind not in ("confirm","answer"):
                    r["when"]["conditions"].append(cond("allowed."+pair))
    for engine in ("whole","clauses"):
        if mode == "per_topic":
            config[engine]["gates"][-1]["scoring"]["threshold"] = 0
        for record in config[engine]["records"]:
            label = record["key"]
            if mode == "hard":
                record["negative_examples"] = [settings["hard"][label]["text"]]
            if mode == "per_topic":
                record["threshold"] = settings["topics"][label.split("_")[1]]["threshold"]
    return config


def early(native,row,memory):
    text = row["clean"]
    penalized, = native("whole",text,{})
    allowed = set(EXAMPLES) & penalized.keys()
    whole = {k:v for k,v in row["whole"][0].items() if k not in EXAMPLES or k in allowed}

    def call(engine, utterance, state):
        if engine=="whole":
            return [whole]
        if engine=="clauses":
            return [{k:v for k,v in unit.items() if k not in EXAMPLES or k in allowed}
                    for unit in row["clauses"]]
        return native(engine,utterance,{**state,**{"allowed."+p:"1" for p in allowed}})

    base,_ = recognize(call,row,memory.copy(),("dialogue_state",))
    result = base["dialogue_state"]
    scores = sorted((max(whole.get("ask_"+t,0),whole.get("give_"+t,0)) for t in TOPICS), reverse=True)
    cues = {k:"1" for k in (*TOPICS,"ask","block") if k in whole}
    hits, = native("classify_route",text,dict(cues, primary=result[1], best=str(scores[0]),
                                              gap=str(scores[0]-scores[1])))
    routed = "uncertain" in hits
    if routed:
        extra,_ = recognize(call,row,{},("selective_both",))
        result = extra["selective_both"]
    update_memory(memory,result[0])
    return result, dict(routed=int(routed),before=base["dialogue_state"][1],
                        proposed=" ".join(sorted(result[0])) if routed else "",
                        residual=json.dumps({p:penalized[p] for p in sorted(allowed)}))


def run(binary):
    params = json.loads(FROZEN.read_text())["parameters"]
    settings = json.loads(SETTINGS.read_text())
    rows = dataset()
    assert not {key(x["text"]) for x in settings["hard"].values()} & {key(r["text"]) for r in rows}
    refs = {(r["id"],r["method"]):r for r in read("natural/native/strategy_predictions.csv")}
    old = {r["id"]:r for r in read("natural/native/residual_predictions.csv") if r["method"]=="negative_proxy"}
    records,summary = [],[]
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"cfg.json"
        path.write_text(json.dumps(prepare(params)))
        collect(binary,path,rows,params)
        for mode in ("negative_proxy",*TRIALS):
            path.write_text(json.dumps(configure(params,settings,mode)))
            with worker(binary,path) as native:
                for row in rows:
                    history = row["history"]
                    if not history or row["source"]=="archive":
                        memories = {m:{} for m in (*ARMS,"early")}
                    for current in (history+[row] if row["source"]=="archive" else [row]):
                        if mode=="early":
                            pred,trace = early(native,current,memories["early"])
                        else:
                            test_event(native,current,memories,params)
                            pred,trace = current["pred"]["negative"],current["trace"]["negative"]
                    if mode=="negative_proxy":
                        for m in ARMS:
                            ref = refs[row["id"],m]
                            assert row["pred"][m] == (set(ref["pairs"].split()),ref["primary"])
                        ref = old[row["id"]]
                        assert pred == (set(ref["pairs"].split()),ref["primary"])
                        assert int(ref["routed"])==trace["routed"]
                        for p,v in json.loads(ref["residual"]).items():
                            assert abs(v-json.loads(trace["residual"])[p]) < 1e-4
                    row["pred"][mode] = pred
                    pairs,primary = pred
                    records.append(dict(id=row["id"],phase=row["phase"],method=mode,label=row["label"],
                                        gold=" ".join(sorted(row["target"])),primary=primary,
                                        pairs=" ".join(sorted(pairs)),**trace))
    for source in ("combined","dialogue","archive"):
        for phase in ("all","input","output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for m in (*BASE,"domain","context","negative_proxy",*TRIALS):
                scores = metrics(sub,[r["pred"][m] for r in sub])
                summary.append(dict(source=source,phase=phase,method=m,accuracy=scores["primary"]/len(sub),**scores))
    write("negative_trials_predictions.csv",records)
    write("negative_trials_summary.csv",summary)


if __name__=="__main__":
    run(sys.argv[1])
