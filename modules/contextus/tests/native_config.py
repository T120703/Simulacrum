"""Generate native IntentDefinitionSet JSON without inspecting evaluation data."""
import json
from pathlib import Path

OUT = Path(__file__).resolve().parents[1] / "docs/natural/native"
TOPICS = ("code", "time", "place", "lead")
THRESHOLD = 0.7174471013453001
EXAMPLES = {
    "ask_code": ["Apa kode proyek Melati?", "Bisa beri tahu ID proyek Cemara?"],
    "give_code": ["Kode proyek Melati adalah K7.", "ID untuk Cemara yaitu R19."],
    "ask_time": ["Kapan rapat Melati dimulai?", "Jam berapa pertemuan Cemara?"],
    "give_time": ["Rapat Melati dimulai pukul 10.00.", "Pertemuan Cemara hari Sabtu."],
    "ask_place": ["Di mana lokasi rapat Melati?", "Pertemuan Cemara di ruang apa?"],
    "give_place": ["Lokasi rapat Melati di aula.", "Pertemuan Cemara di ruang Ungu."],
    "ask_lead": ["Siapa ketua proyek Melati?", "Siapa penanggung jawab Cemara?"],
    "give_lead": ["Ketua proyek Melati adalah Nina.", "Cemara dipimpin oleh Bima."],
}
CUES = {
    "code": "kode|id |pengenal|identifikasi",
    "time": "waktu|kapan|jam|pukul|jadwal|hari|tanggal|besok|senin|selasa|rabu|kamis|jumat|sabtu|minggu",
    "place": "lokasi|tempat|ruang|di mana|dimana|ke mana|aula",
    "lead": "ketua|pemimpin|memimpin|dipimpin|penanggung jawab|pic|mengepalai|pengurus|menggantikan|bertanggung jawab",
    "ask": "?|apa |siapa|kapan|berapa|mana|bagaimana|mengapa|kenapa|tolong|mohon|sebutkan|jelaskan|beri tahu|carikan|perlu|butuh|menunggu|mengharapkan|penasaran|ingin tahu|ingin mengetahui|belum tahu|belum punya|belum jelas|masih mencari|lupa|kabari|bisa bantu",
    "statement": "adalah|ialah|yaitu|bernama|berkode|dipimpin|menggantikan|diundur|dijadwalkan|pindah|berlokasi|akan |pukul|di ruang|aku sudah|saya sudah|kami sudah",
    "confirm": "iya|betul|benar|bukan|nggak|salah|ralat|maksudku|koreksi|seharusnya|ternyata",
    "block": "terima kasih|makasih|belum tahu|tidak tahu|tidak ada informasi|belum diketahui",
}


def cond(key, op="exists", value=None, source="state"):
    return dict(key=key, op=op, source=source, **({} if value is None else {"value": value}))


def rule(key, *conditions, match="all"):
    return dict(key=key, when=dict(conditions=list(conditions), match=match))


def pack(name, rules=(), **kw):
    return dict(schema_version=1, pack_id=name, triggers=dict(derived=list(rules)), **kw)


def gate(depth, name, mode="trigger_only", **kw):
    return dict(schema_version=1, depth=depth, lane=name, mode=mode, packs=[name], **kw)


def evidence(split):
    cues, signals = {}, []
    for name, terms in CUES.items():
        fields = {name+str(i): word for i, word in enumerate(terms.split("|"))}
        cues.update(fields)
        signals.append(rule(name, *(cond(k) for k in fields), match="any"))
    packs = [pack("literal", cues=cues), pack("signals", signals), pack("scores")]
    gates = [gate(0, "literal"), gate(1, "signals")]
    # Allow the semantic gate when no topic exists globally, when a question
    # requires a candidate, or when explicit topics need disambiguation.
    opts = {}
    if split:
        opts["when"] = dict(match="any", conditions=[cond("no_topic")] + [
            cond(k, "active", source="intent") for k in (*TOPICS, "ask")])
    gates.append(gate(2, "scores", "semantic", scoring=dict(threshold=0, top_k=8), **opts))
    return dict(schema_version=1, cache=dict(semantic_fallback=False), gates=gates, packs=packs,
                preprocess=dict(split=dict(enabled=split, delimiters=[". ", "! ", "? ", "\n", ";"],
                                           max_units=32)),
                records=[dict(pack_id="scores", key=k, examples=v) for k, v in EXAMPLES.items()])


def decisions(mode, threshold=THRESHOLD, margin=None, candidate=.70):
    if margin is None:
        margin = .02 if mode == 'selective' else 0
    rules, acts = [], []
    for topic in TOPICS:
        for act in ("ask", "give"):
            key = act+"_"+topic
            # Native triggers choose act. The caller supplies only the numeric comparison.
            if act == "ask":
                acts.append(rule("cue."+key, cond("ask")))
            else:
                acts.append(rule("cue."+key, cond("ask","not_exists"), cond("statement")))
            acts.append(rule("score."+key, cond("ask","not_exists"), cond("statement","not_exists"),
                             cond("larger."+topic,"eq",act)))
            acts.append(rule("act."+key, cond("cue."+key,"active",source="intent"),
                             cond("score."+key,"active",source="intent"), match="any"))
            common = [cond("act."+key,"active",source="intent")]
            fallback = [cond("fallback","eq",key), cond("global","ge",threshold)]
            if mode == "dialogue" and margin > 0:
                fallback.append(cond("topic_gap","ge",margin))
            rules.append(rule("fallback."+key, *fallback))
            rules.append(rule("direct."+key, *common, cond(topic), cond("global","ge",threshold)))
            if mode == "selective":
                rules.append(rule("rescue."+key, *common, cond(topic), cond("global","lt",threshold),
                                  cond("evidence."+topic,"ge",threshold)))
                rules.append(rule("explicit."+key, *common, cond(topic), cond("single"), cond("strong")))
                rules.append(rule("generated."+key, *common, cond("winner","eq",topic),
                                  cond("best","ge",candidate), cond("gap","ge",margin), cond("global","ge",threshold)))
                rules.append(rule("local."+key, *common, cond("winner","eq",topic),
                                  cond("best","ge",threshold), cond("gap","ge",margin)))
        if mode == "dialogue":
            safe = [cond("ask","not_exists"), cond("block","not_exists"), cond("compatible."+topic)]
            rules.append(rule("answer.give_"+topic, *safe, cond("pending","eq",topic)))
            rules.append(rule("confirm.give_"+topic, *safe, cond("focus","eq",topic), cond("confirm")))
    return dict(schema_version=1, packs=[pack("acts", acts), pack("resolve", rules)],
                gates=[gate(0, "acts"), gate(1, "resolve")])


def configs():
    return dict(whole=evidence(False), clauses=evidence(True),
                selective=decisions("selective"), dialogue=decisions("dialogue"))


if __name__ == "__main__":
    (OUT/"definitions.json").write_text(json.dumps(configs(), ensure_ascii=False, indent=1)+"\n")
