"""Retrieve two additional negative exemplars per key for E22 proposals only."""
import csv
import json
import sys
from pathlib import Path
from tempfile import TemporaryDirectory
from fusion_cross import cross
from fusion_negative import DIR, OUT, worker, evaluation, NEGATIVES

EXTRA={
    "ask_code":["Apa kode bank untuk transfer antarbank?", "Bagaimana cara mengganti PIN kartu debit?"],
    "give_code":["Nomor seri mesin ada di bagian bawah.", "Kode kesalahan printer saya E42."],
    "ask_time":["Jam berapa kereta terakhir berangkat?", "Kapan masa berlaku paspor habis?"],
    "give_time":["Penerbangan ditunda sampai pukul sembilan.", "Batas pembayaran listrik hari Selasa."],
    "ask_place":["Di mana letak mesin ATM terdekat?", "Alamat bengkel resmi itu di mana?"],
    "give_place":["Kunci mobil ada di laci meja.", "Rumah nenek berada di tepi danau."],
    "ask_lead":["Siapa pemimpin negara itu?", "Siapa kapten kesebelasan nasional?"],
    "give_lead":["Nahkoda kapal itu bernama Rudi.", "Mira adalah direktur sebuah bank."],
}


def collect(binary):
    with (DIR/"recovery_predictions.csv").open() as f:
        records={(r["id"],r["model"]):set(r["pairs"].split()) for r in csv.DictReader(f)}
    queries={r["id"]:r["clean"] for events in (evaluation(),cross()) for r,_,scored in events
             if scored and records[r["id"],"E22_agree"]-records[r["id"],"E18"]}
    retrieve_extra(binary,queries,DIR/"multi_negative.json")


def retrieve_extra(binary,queries,destination):
    scores={i:{} for i in queries}
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"negative.json"
        for j in range(2):
            config=json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
            for engine in ("whole","clauses"):
                for rec in config[engine]["records"]:
                    rec["examples"]=[EXTRA[rec["key"]][j]]
            path.write_text(json.dumps(config))
            with worker(binary,path) as call:
                for i,text in queries.items():
                    hits,=call("whole",text,{})
                    for key in NEGATIVES:
                        scores[i].setdefault(key,[]).append(hits[key])
    destination.write_text(json.dumps(dict(examples=EXTRA,scores=scores),indent=2)+"\n")


if __name__=="__main__":
    collect(sys.argv[1])
