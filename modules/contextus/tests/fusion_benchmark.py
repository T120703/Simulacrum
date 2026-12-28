"""Deterministic transfer benchmark. First label is primary. No model predictions in generation."""
import sys,json,hashlib
from pathlib import Path
from tempfile import TemporaryDirectory
from fusion_cross import cross,key,EXAMPLES
from fusion_negative import training,evaluation,DIR,OUT,worker,NEGATIVES

SCENES=[
"lokakarya batik","sensus burung","latihan evakuasi","klinik literasi","uji coba robot",
"pameran keramik","pelatihan wasit","konservasi karang","kelas fotografi","penanaman bakau"]
PATTERNS="""al Siapa koordinator {s} di {d}?
gl Urusan lapangan dipegang {n}.
at Kapan pengarahan tim {s} itu?
gt Catat ya, {t}.

ac Aku perlu nomor registrasi {s} wilayah {d}.
gc Di formulir tertera {c}.
ap Kalau mau datang ke {s} di {d}, ke mana?
gp Langsung ke {p} saja.

gt Agenda {s} digeser ke {t}.
ap Oke, titik kumpul {s} untuk peserta {d} di mana?
gp Kita ketemu di {p}.
al Siapa yang memimpin sesi {s} di {d} nanti?

gc ID kegiatan {s} kali ini {c}.
al Yang bertanggung jawab atas {s} cabang {d} siapa?
gl {n} yang jadi penanggung jawabnya.
at Terus jadwal {s} cabang {d} sudah keluar belum, jam berapa?

at,ap Kapan dan di mana pembukaan {s} wilayah {d}?
gt,gp Mulai {t} di {p}.
ac Untuk laporan {s} di {d}, kodenya apa?
gc Gunakan referensi {c} untuk laporan itu.

ap,al Lokasi {s} di {d} di mana dan siapa PIC-nya?
gp,gl Di {p}, kontak utamanya {n}.
at Kita mulai {s} di {d} jam berapa sih?
gt Kalau sesuai undangan, {t}.

gl,ac {n} memimpin {s}. Berapa ID acaranya?
gc,at Nomor agendanya {c}. Kapan mulai?
gt Pertemuan pertama dijadwalkan {t}.
o Makasih, catatan untuk {s} di {d} sudah lengkap.

ap Aku lupa alamat pertemuan {s} di {d}, bisa diingatkan?
gp,at Di {p}. Kamu tahu jam mulainya?
gt Kalau nggak salah {t}.
o Oke, aku siapkan materi {s} untuk rombongan {d}.

al Untuk {s} di {d} siapa yang pegang kendali?
gl {n}.
ac Kode {s} yang di {d} masih ingat?
gc {c}.

ap Lokasi terakhir untuk {s} cabang {d}?
gp {p}.
at Tanggal dan jam {s} wilayah {d}?
gt {t}.

gc,gl Referensi {s} adalah {c}, ketuanya {n}.
ap Di mana {s} untuk warga {d} diselenggarakan?
gp Pelaksanaannya di {p}.
o Berarti perlengkapan {s} milik {d} perlu dibawa juga ya.

ac,at Apa kode dan kapan jadwal {s} untuk kelompok {d}?
gc,gt {c}, waktunya {t}.
al Siapa ketua pelaksana {s} kelompok {d}?
gl Sekarang {n} menggantikan koordinator lama.

gl PIC {s} dari {d} sudah diganti, sekarang {n}.
o Apa alasan penggantian panitia {s} di {d}?
o Katanya karena pembagian kerja tim {s} di {d} berubah.
o Semoga persiapan {s} di {d} lancar.

gt,ac {s} di {d} akan berlangsung {t}. Kode kegiatannya?
gc,gp Nomornya {c}, tempatnya di {p}.
o Aku kabari peserta {s} dari {d} dulu.
o Siap, kirim juga daftar perlengkapan {s} untuk {d}.

o Ada yang tahu kode area telepon {d}?
o Aku cuma punya nomor kantor {d}, bukan kode areanya.
o Kalau kode pos pusat {d} berapa?
o Coba cek direktori alamat {d} yang terbaru.

o Jam operasional toko alat {s} di {d} sampai kapan?
o Toko dekat pasar {d} tutup {t}.
o Ada cabang lain dekat {p}?
o Belum ada daftar cabang untuk daerah {d} setahuku.

o Siapa pemimpin redaksi koran mingguan {d}?
o Di halaman depan tertulis nama {n}.
o Di mana kantor redaksi {d} berada?
o Alamat redaksinya dekat {p}.

o Kode diskon {c} untuk beli alat {s} gagal terus.
o Sudah cek masa berlaku voucher {c}?
o Batasnya {t}, masih lama kok.
o Hubungi layanan pelanggan dan sebutkan kupon {c}.

o Di mana bisa beli tiket bus ke {d}?
o Loket terdekat ada di seberang {p}.
o Jam keberangkatan terakhir ke {d}?
o Bus terakhir dari terminal berangkat {t}.

o {n} baru mengirim tautan berita tentang {s}.
o Bagaimana pendapatmu tentang artikel {s} dari {n}?
o Foto {s} di {d} bagus tetapi tulisannya kepanjangan.
o Bisa diringkas kalau kamu kirim isi artikel {s} di {d}."""


def cases():
    seen={key(r["clean"]) for events in (training(),evaluation(),cross()) for r,_,_ in events}
    aliases={a+b:x+"_"+y for a,x in zip("ag",["ask","give"]) for b,y in zip("clpt",["code","lead","place","time"])}
    for j,block in enumerate(PATTERNS.split("\n\n")):
        for i,s in enumerate(SCENES):
            num=j*10+i
            d="Wonosari Tegal Salatiga Bogor Manado Kupang Palu Cilegon Madiun Ambon".split()[(i+j)%10]
            n="Gita Dedi Salma Banu Tia Galih Reza Yuni Tari Bagas".split()[i]+" "+"Murni Kartika Kumala Aditya Utama Lestari Wijaya Putra Larasati Pradana Rahayu Setiawan Surya Saputra Mahendra Astuti Purnama Jaya Raharja Kusuma".split()[j]
            p="balai pendopo aula gedung studio sanggar wisma paviliun sekretariat ruang".split()[i]+" "+d+f" blok {j+1}"
            t=f"{j+1} Oktober pukul {8+i}.30"
            c=f"WK-{401+num}"
            for k,line in enumerate(block.splitlines()):
                tag,fmt=line.split(" ",1)
                text=fmt.format(**locals())
                assert key(text) not in seen,text
                seen.add(key(text))
                labels=[aliases[a] for a in tag.split(",") if a!="o"]
                yield dict(id=f"B{num+1}.{k+1}",clean=text.casefold(),phase=("input","output")[k%2],
                           source="E32",label=labels[0] if labels else "other",target=labels)


def load():
    for r in json.loads((DIR/"benchmark32.json").read_text()):
        r["target"]=set(r["target"])
        yield r,r["id"].endswith(".1"),True


def collect(binary,negative):
    config=json.loads((OUT/"memoria_calibrated_definitions.json").read_text())
    if negative:
        for engine in ("whole","clauses"):
            for rec in config[engine]["records"]:
                rec["examples"]=[NEGATIVES[rec["key"]]]
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"cfg.json"
        path.write_text(json.dumps(config))
        dest=DIR/("benchmark32_neg.jsonl" if negative else "benchmark32_pos.jsonl")
        with worker(binary,path) as call,dest.open("w") as out:
            for r,_,_ in load():
                text=r["clean"]
                whole,=call("whole",text,{})
                if negative:
                    row=dict(scores={k:whole[k] for k in EXAMPLES})
                else:
                    units=call("clauses",text,{} if set(whole)&{"code","lead","time","place"} else {"no_topic":"1"})
                    row=dict(whole=whole,units=units)
                print(json.dumps(dict(id=r["id"],**row)),file=out,flush=True)


if __name__=="__main__":
    if len(sys.argv)==1:
        data=list(cases())
        assert len(data)==800
        path=DIR/"benchmark32.json"
        path.write_text(json.dumps(data,ensure_ascii=False,indent=2)+"\n")
        print(hashlib.sha256(path.read_bytes()).hexdigest())
    else:
        collect(sys.argv[1],sys.argv[2]=="neg")
