"""Build a frozen, provenance-tagged Indonesian evaluation fixture."""
import json
from collections import Counter
from score_clauses import DOCS, read, mixed

OUT = DOCS / "benchmark700"
topics = ["code", "time", "place", "lead"]
groups = ["user_question", "user_update", "llm_answer", "llm_followup", "explicit", "implicit", "unknown"]


def build():
    labels = {r["case"]: r["pairs"].split() for r in read("output_acts.csv")}
    rows = []

    def add(group, fold, phase, text, label, pairs, origin, source):
        rows.append(dict(id=len(rows)+1, category=groups[group], fold=fold, phase=phase,
                         origin=origin, source=source, text=text, label=label, pairs=sorted(pairs)))

    for file in ("intent_results", "intent_reverse"):
        for x in json.loads((DOCS / (file + ".json")).read_text()):
            i = x["case"]
            if i <= 32:
                add(int(i > 24), 0, "input", x["input"], x["expected"], [x["expected"]], "legacy_user", i)
            if i <= 40:
                pairs, label = labels[str(i)], x["output_label"]
                group = (5 if i in (31,39) else 4) if mixed(set(pairs)) else (
                    6 if label == "other" else 3 if label.startswith("ask_") else 2)
                add(group, 0, "output", x["output"], label, pairs, "legacy_llm", i)

    projects = "Akasia Bakau Cendana Damar Eboni Flamboyan Gaharu Harum Indah Jati Kapas Lontar Meranti Nanas Ombak Pinus Rimba Sawo Tanjung Ulin Vanda Waru Ylang Zaitun Bambu".split()
    leads = "Tari Adi Bela Citra Doni Eko Fitri Gita Hadi Intan Joko Kiki Laras Mira Niko Oscar Putri Ratih Sinta Tio Umar Vina Wawan Yuni Zaki".split()
    rooms = "Timur Barat Utara Selatan Tengah Bintang Bulan Surya Komet Bumi Lima Tujuh Delapan Dua Tiga Mawar Teratai Dahlia Tulip Sakura Perak Emas Tembaga Kristal Kaca".split()
    # Rotate names, times and topics within each disjoint family of phrasings.
    for g, name in enumerate(groups):
        need = 100 - sum(r["category"] == name for r in rows)
        for n in range(need):
            f, t, v = n % 5, (n//5) % 4, n//20
            j = f*5 + (v+t+g)%5
            p = projects[j]
            values = [f"{p[:3].upper()}{200+j}", f"{8+j%9:02d}.{15*(j%4):02d}", "ruang "+rooms[j], leads[j]]
            fields = [
                ["kode proyek","waktu rapat","lokasi rapat","ketua proyek"],
                ["ID proyek","jadwal pertemuan","tempat pertemuan","penanggung jawab"],
                ["nomor identifikasi","jam mulai rapat","ruang rapat","nama pemimpin"],
                ["pengenal proyek","waktu pertemuan","lokasi pertemuan","PIC"],
                ["kode tim","jam rapat","tempat rapat","koordinator tim"]][f]
            field, val = fields[t], values[t]
            asked = [
                [f"Apa kode proyek {p}?", f"Kapan rapat {p} dimulai?", f"Di mana rapat {p} berlangsung?", f"Siapa ketua proyek {p}?"][t],
                f"Bisa cek {field} {p} untuk saya?",
                f"Aku perlu {field} {p} sebelum berangkat.",
                f"Untuk {p}, {field} yang terbaru itu {['apa','kapan','di mana','siapa'][t]}?",
                f"Tolong kirim {field} {p} ke saya."]
            update = [f"{field.capitalize()} {p} adalah {val}.",
                      f"Catat ya, {field} {p} sekarang {val}.",
                      f"Aku baru menerima konfirmasi bahwa {field} {p} sudah ditetapkan menjadi {val}.",
                      f"Ada revisi untuk {p}. {field.capitalize()} yang benar {val}.",
                      f"Yang tercantum sebagai {field} {p} di undangan itu {val}."]
            answer = [f"Menurut catatan saya, {field} {p} adalah {val}.",
                      f"Untuk {p}, saya menemukan {val} sebagai {field} terbaru.",
                      f"Ya, {field} {p} sudah dikonfirmasi. Nilainya {val}.",
                      f"Dari dokumen {p}, {field} yang Anda cari ialah {val}.",
                      f"Silakan gunakan {val} sebagai {field} {p}."]
            follow = [f"Apakah {field} {p} masih {val}?",
                      f"Boleh saya tahu {field} {p} yang baru?",
                      f"Anda menyebut {p}. Bisa konfirmasi {field} yang berlaku?",
                      f"Sebelum saya lanjut, {field} {p} yang mana yang Anda maksud?",
                      f"Saya ingin memastikan satu hal. Benarkah {field} {p} sudah berubah menjadi {val}?"]
            phase = "input" if g < 2 or (g >= 4 and (v+t+f)%2 == 0) else "output"
            if g < 4:
                text = [asked,update,answer,follow][g][f]
                label = ("ask_" if g in (0,3) else "give_") + topics[t]
                pairs = [label]
            elif g < 6:
                u = (t+1+(v+f)%3)%4
                b = fields[u]
                statement = [f"{field.capitalize()} {p} sudah pasti {val}.",
                             f"Untuk {p}, {field} ditetapkan menjadi {val}.",
                             f"Menurut tim {p}, {field} yang benar adalah {val}.",
                             f"{field.capitalize()} {p} telah berubah menjadi {val}.",
                             f"Dalam catatan {p}, {field} tercantum sebagai {val}."][f]
                direct = [f"Bagaimana dengan {b}?", f"Apakah {b} juga berubah?",
                          f"Bisa beri tahu {b} yang berlaku?", f"Sudah ada kabar soal {b}?",
                          f"Boleh saya tahu {b} terbaru?"][f]
                indirect = [f"Saya masih perlu informasi tentang {b}.", f"Yang belum saya tahu tinggal {b}.",
                            f"Kalau ada, mohon kabari saya soal {b}.", f"Saya masih menunggu konfirmasi {b}.",
                            f"Aku belum punya rincian {b}, barangkali kamu bisa membantu."][f]
                text = statement + " " + (direct if g == 4 else indirect)
                label = "ask_"+topics[u]
                pairs = ["give_"+topics[t], label]
            else:
                texts = [
                    ["Berapa biaya operasional {p}?", "Tolong periksa anggaran {p}.", "Dana {p} sudah cair.", "Berapa sisa kas {p}?"],
                    ["Saya tidak tahu ID proyek {p}.", "Belum ada informasi tentang jadwal {p}.", "Lokasi {p} belum diketahui.", "Saya tidak memiliki data ketua {p}."],
                    ["Bagaimana cuaca di {p}?", "Jelaskan arti nama {p}.", "Tolong buatkan logo {p}.", "Apa warna yang cocok untuk {p}?"],
                    ["Terima kasih atas bantuan untuk {p}.", "Baik, saya catat soal {p}.", "Semoga {p} lancar!", "Sampai jumpa, tim {p}."],
                    ["Kode sumber aplikasi {p} perlu diperiksa.", "Jam dinding di kantor {p} rusak.", "Ruang penyimpanan server {p} habis.", "Siapa pencipta logo {p}?"]]
                text, label, pairs = texts[f][t].format(p=p), "other", []
            add(g, f+1, phase, text, label, pairs, "synthetic_assistant" if phase=="output" else "synthetic_user", n)
    assert Counter(r["category"] for r in rows) == {g:100 for g in groups}
    assert len({r["text"] for r in rows}) == 700
    return rows


if __name__ == "__main__":
    (OUT / "cases.json").write_text(json.dumps(build(), ensure_ascii=False, indent=2)+"\n")
