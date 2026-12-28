"""Compare the two native selectors with independent state and identical Memoria evidence."""
import json
from pathlib import Path
import sys
from tempfile import TemporaryDirectory

from calibrate_memoria import FROZEN, definitions
from combine_memoria import VARIANTS, step
from conditional_memoria import BASE, NAME, event, selector
from context_natural import histories
from memoria_scores import worker
from native_config import OUT, TOPICS, cond, gate, pack, rule
from native_natural import recognize, update_memory, write
from natural import dataset, metrics, read

NEW = "uncertain_only"
PREVIOUS = (*BASE, NAME)


def routing(params):
    sb, ds = params["selective_both"], params["dialogue_state"]
    evidence = rule("evidence", *(cond(k) for k in (*TOPICS, "ask")), match="any")
    uncertain = rule("uncertain", cond("primary","eq","other"), cond("block","not_exists"),
                     cond("evidence","active",source="intent"), cond("best","ge",sb["candidate"]),
                     cond("gap","ge",sb["margin"]), cond("gap","lt",ds["margin"]))
    unknown = rule("unknown", cond("primary","eq","other"),
                   cond("uncertain","not_active",source="intent"))
    resolved = rule("resolved", cond("primary","ne","other"))
    return dict(schema_version=1,
                packs=[pack("check",[evidence]), pack("route",[uncertain,resolved]), pack("reject",[unknown])],
                gates=[gate(0,"check"),gate(1,"route"),gate(2,"reject")])


def trial(native, row, memories, params):
    trace = {}

    def compare(call, current, states):
        memory = states[NEW]
        initial, confidence = recognize(call, current, memory.copy(), ("dialogue_state",))
        result = initial["dialogue_state"]
        text = current["clean"]
        whole, = call("whole", text, {})
        scores = sorted((max(whole.get("ask_"+t, 0), whole.get("give_"+t, 0))
                         for t in TOPICS), reverse=True)
        gap = scores[0]-scores[1]
        cues = {k:"1" for k in (*TOPICS,"ask","block") if k in whole}
        hits, = call("classify_route", text, dict(cues, primary=result[1], best=str(scores[0]), gap=str(gap)))
        status, = set(hits) & {"resolved","unknown","uncertain"}
        sb = params["selective_both"]
        eligible = ("block" not in cues and bool(cues) and scores[0] >= sb["candidate"]
                    and sb["margin"] <= gap < params["dialogue_state"]["margin"])
        assert status == ("resolved" if result[0] else "uncertain" if eligible else "unknown")
        if status == "uncertain":
            fallback, _ = recognize(call, current, {}, ("selective_both",))
            result = fallback["selective_both"]
        update_memory(memory, result[0])
        trace.update(status=status, before=initial["dialogue_state"][1], gap=gap,
                     confidence=confidence, cues=" ".join(sorted(cues)), routed=int(status=="uncertain"))
        pred, score = step(call, current, states)
        pred[NEW] = result
        return pred, score

    predictions, old = event(native, row, memories, compare=compare)
    trace["old_routed"] = old["routed"]
    return predictions, trace


def run(binary):
    params = json.loads(FROZEN.read_text())["parameters"]
    config = definitions(params)
    assert config == json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    config.update(selector=selector(), classify_route=routing(params))
    refs = {(r["id"],r["method"]):r for file in ("memoria_combined_predictions","conditional_predictions")
            for r in read("natural/native/"+file+".csv")}
    rows = dataset()
    assert len(rows)==81 and len(refs)==405
    records, summary = [], []
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"definitions.json"
        path.write_text(json.dumps(config))
        with worker(binary,path) as native:
            for row,history in zip(rows,histories(rows),strict=True):
                if not history or row["source"]=="archive":
                    memories = {k:{} for k in ("baseline",*VARIANTS,NAME,NEW)}
                    if history:
                        trial(native,history[0],memories,params)
                pred,trace = trial(native,row,memories,params)
                row["pred"] = pred
                for m,(pairs,primary) in pred.items():
                    entry = dict(id=row["id"], previous=history[0]["id"] if history else "",
                                 phase=row["phase"], method=m, label=row["label"], gold=" ".join(sorted(row["target"])),
                                 primary=primary, pairs=" ".join(sorted(pairs)))
                    if m in PREVIOUS:
                        ref = refs[row["id"],m]
                        if any(ref[k]!=v for k,v in entry.items()) or abs(trace["confidence"]-float(ref["confidence"]))>1e-4:
                            raise ValueError(f"Baseline drift {m} {row['id']}")
                        if m == NAME:
                            assert int(ref["routed"]) == trace["old_routed"]
                    else:
                        records.append(dict(entry,**trace))
    for source in ("combined","dialogue","archive"):
        for phase in ("all","input","output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for m in (*PREVIOUS,NEW):
                scores = metrics(sub,[r["pred"][m] for r in sub])
                summary.append(dict(source=source,phase=phase,method=m,accuracy=scores["primary"]/len(sub),**scores))
    (OUT/"uncertain_selector.json").write_text(json.dumps(config["classify_route"],indent=2)+"\n")
    write("uncertain_predictions.csv",records)
    write("uncertain_summary.csv",summary)


if __name__ == "__main__":
    run(sys.argv[1])
