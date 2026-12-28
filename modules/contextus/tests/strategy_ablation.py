"""Independent native fallback experiments; no evaluation labels enter the selector."""
import json
import sys
from tempfile import TemporaryDirectory
from pathlib import Path
from calibrate_memoria import FROZEN, definitions
from combine_memoria import VARIANTS
from conditional_memoria import NAME, selector
from context_natural import histories
from memoria_scores import worker
from native_config import OUT, TOPICS, cond, gate, pack, rule
from native_natural import recognize, update_memory, write
from natural import dataset, metrics, read, key
from uncertain_memoria import NEW, PREVIOUS, routing, trial

ARMS = ("domain", "context", "negative")
BASE = (*PREVIOUS, NEW)
NEGATIVES = {
    "ask_code": "Apa arti kode pos di alamat ini?",
    "give_code": "Kode kupon belanja saya sudah kedaluwarsa.",
    "ask_time": "Berapa harga jam dinding ini?",
    "give_time": "Jam buka toko berubah selama liburan.",
    "ask_place": "Di mana tempat wisata paling dekat?",
    "give_place": "Lokasi pengiriman barang ada di gudang.",
    "ask_lead": "Siapa ketua klub sepak bola itu?",
    "give_lead": "Pemimpin orkestra itu seorang pianis.",
}


def selectors(params):
    words = "proyek rapat pertemuan briefing evaluasi koordinasi agenda".split()
    cues = {"domain"+str(i): w for i,w in enumerate(words)}
    markers = [rule("scope", *(cond(k) for k in cues), match="any"),
               rule("topic", *(cond(t) for t in TOPICS), match="any")]
    domain = rule("route_domain", cond("uncertain"), cond("scope","active",source="intent"),
                  cond("topic","active",source="intent"))
    # A prior topic can support a weak candidate even below the usual margin.
    context = [rule("route_"+k, cond("primary","eq","other"), cond("block","not_exists"),
                    cond("best","ge",params["dialogue_state"]["threshold"]),
                    cond("gap","lt",params["dialogue_state"]["margin"]),
                    cond(k,"eq",t), cond("near_"+t)) for k in ("pending","focus") for t in TOPICS]
    for i,r in enumerate(context):
        r["key"] += "_"+str(i)
    return dict(schema_version=1, packs=[pack("words", cues=cues), pack("markers",markers),
                pack("filters",[domain,*context])],
                gates=[gate(0,"words"),gate(1,"markers"),gate(2,"filters")])


def prepare(params):
    cfg = definitions(params)
    assert cfg == json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    cfg.update(selector=selector(), classify_route=routing(params), filters=selectors(params))
    return cfg


def collect(binary, path, rows, params):
    # Save positive evidence per event and replay the six older strategies.
    refs = {(r["id"],r["method"]):r for file in ("memoria_combined","conditional","uncertain")
            for r in read("natural/native/"+file+"_predictions.csv")}
    assert len(rows)==81 and len(refs)==486
    with worker(binary,path) as native:
        def call(engine,text,state):
            result = native(engine,text,state)
            if engine in ("whole","clauses"):
                current[engine] = result
            return result
        for row,h in zip(rows,histories(rows),strict=True):
            if not h or row["source"]=="archive":
                memories = {k:{} for k in ("baseline",*VARIANTS,NAME,NEW)}
            row["history"] = h
            for current in (h+[row] if row["source"]=="archive" else [row]):
                pred, trace = trial(call,current,memories,params)
            row["pred"] = pred
            for method in BASE:
                ref = refs[row["id"],method]
                assert (ref["previous"],ref["label"],set(ref["gold"].split()),ref["phase"]) == (
                    h[0]["id"] if h else "",row["label"],row["target"],row["phase"])
                assert pred[method] == (set(ref["pairs"].split()),ref["primary"])
                assert abs(trace["confidence"]-float(ref["confidence"])) < 1e-4


def test_event(native,row,memories,params):
    text = row["clean"]
    whole, = row["whole"]
    scores = {t:max(whole.get("ask_"+t,0),whole.get("give_"+t,0)) for t in TOPICS}
    best, second = sorted(scores.values(),reverse=True)[:2]
    cues = {k:"1" for k in (*TOPICS,"ask","block") if k in whole}
    near = {"near_"+t:"1" for t,v in scores.items() if best-v < params["dialogue_state"]["margin"]}

    def call(engine, utterance, state):
        if engine in ("whole","clauses"):
            return row[engine]
        return native(engine,utterance,state)

    for arm in ARMS:
        memory = memories[arm]
        initial, _ = recognize(call,row,memory.copy(),("dialogue_state",))
        result = initial["dialogue_state"]
        state = dict(cues, primary=result[1], best=str(best), gap=str(best-second))
        status, = native("classify_route",text,state)
        uncertain = "uncertain" in status
        if uncertain:
            state["uncertain"] = "1"
        selected, = native("filters",text,{**state,**near,**memory})
        routed = {"domain":"route_domain" in selected,
                  "context":any(k.startswith(("route_focus","route_pending")) for k in selected),
                  "negative":uncertain}[arm]
        assert not (routed and result[0])
        proposed, residual = set(), {}
        if routed:
            fallback, _ = recognize(call,row,{},("selective_both",))
            proposed, primary = fallback["selective_both"]
            result = proposed, primary
            if arm=="negative" and proposed:
                # Only this arm fetches the penalized scores. Keep positive residuals
                # above the frozen selective margin, never reuse the raw cosine cutoff.
                penalized, = native("whole",text,{})
                residual = {p:penalized.get(p,0) for p in proposed}
                kept = {p for p in proposed if p in penalized}
                result = kept, max(sorted(kept),key=residual.get,default="other")
        update_memory(memory,result[0])
        row.setdefault("pred",{})[arm] = result
        row.setdefault("trace",{})[arm] = dict(routed=int(routed),before=initial["dialogue_state"][1],
            proposed=" ".join(sorted(proposed)),residual=json.dumps(residual,sort_keys=True))


def run(binary):
    params = json.loads(FROZEN.read_text())["parameters"]
    cfg = prepare(params)
    rows = dataset()
    assert not {key(x) for x in NEGATIVES.values()} & {key(r["text"]) for r in rows}
    with TemporaryDirectory() as tmp:
        path = Path(tmp)/"definitions.json"
        path.write_text(json.dumps(cfg))
        collect(binary,path,rows,params)
        for engine in ("whole","clauses"):
            for record in cfg[engine]["records"]:
                record["negative_examples"] = [NEGATIVES[record["key"]]]
            cfg[engine]["gates"][-1]["scoring"]["threshold"] = params["selective_both"]["margin"]
        path.write_text(json.dumps(cfg))
        with worker(binary,path) as native:
            for r in rows:
                if not r["history"] or r["source"]=="archive":
                    memories = {m:{} for m in ARMS}
                    for h in r["history"]:
                        test_event(native,h,memories,params)
                test_event(native,r,memories,params)
    records,summary = [],[]
    for r in rows:
        for m in ARMS:
            pairs,primary = r["pred"][m]
            records.append(dict(id=r["id"],phase=r["phase"],method=m,label=r["label"],
                gold=" ".join(sorted(r["target"])),primary=primary,pairs=" ".join(sorted(pairs)),**r["trace"][m]))
    for source in ("combined","dialogue","archive"):
        for phase in ("all","input","output"):
            sub = [r for r in rows if source in ("combined",r["source"]) and phase in ("all",r["phase"])]
            for m in (*BASE,*ARMS):
                scores = metrics(sub,[r["pred"][m] for r in sub])
                summary.append(dict(source=source,phase=phase,method=m,accuracy=scores["primary"]/len(sub),**scores))
    (OUT/"strategy_filters.json").write_text(json.dumps(dict(filters=cfg["filters"],negative=cfg["whole"]),indent=2)+"\n")
    write("strategy_predictions.csv",records)
    write("strategy_summary.csv",summary)


if __name__=="__main__":
    run(sys.argv[1])
