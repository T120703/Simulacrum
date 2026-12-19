#include "agent/pipeline/memory_activation_bridge.hpp"
#include "cognitive/memory_activation/memory_activation.hpp"
#include "memory/memory_config.hpp"
#include "memory/memory_store.hpp"
#include "memory/machina_embedding_adapter.hpp"
#include "memory/template_registry.hpp"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace fs = std::filesystem;
using namespace simulacrum;

namespace {

constexpr std::size_t kAt = 5;

void require(bool condition, const std::string& message) {
    if (!condition) throw std::runtime_error("CALIBRATION GAGAL: " + message);
}

struct TempDir {
    fs::path path;
    TempDir() {
        const auto tick = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::absolute(fs::temp_directory_path()) / ("simulacrum-cal-" + std::to_string(tick));
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

class CalibrationCachingEmbedder final : public memory::MemoryEmbeddingAdapter {
public:
    explicit CalibrationCachingEmbedder(std::shared_ptr<memory::MemoryEmbeddingAdapter> backend)
        : backend_(std::move(backend)) {}

    bool initialize(const std::string& path) override {
        clear_cache();
        return backend_->initialize(path);
    }
    bool ready() const override { return backend_->ready(); }
    int32_t dimension() const override { return backend_->dimension(); }
    memory::EmbeddingIdentityInfo identity() const override { return backend_->identity(); }

    void clear_cache() {
        std::lock_guard<std::mutex> lock(mutex_);
        cache_.clear();
    }

    std::vector<float> embed(const std::string& text) override {
        if (text.empty()) return {};
        {
            std::lock_guard<std::mutex> lock(mutex_);
            const auto it = cache_.find(text);
            if (it != cache_.end()) return it->second;
        }
        auto vector = backend_->embed(text);
        if (!vector.empty()) {
            std::lock_guard<std::mutex> lock(mutex_);
            cache_.emplace(text, vector);
        }
        return vector;
    }

private:
    std::shared_ptr<memory::MemoryEmbeddingAdapter> backend_;
    std::mutex mutex_;
    std::unordered_map<std::string, std::vector<float>> cache_;
};

class CalibrationMockEmbedder final : public memory::MemoryEmbeddingAdapter {
public:
    bool initialize(const std::string&) override { return true; }
    bool ready() const override { return true; }
    int32_t dimension() const override { return 12; }
    memory::EmbeddingIdentityInfo identity() const override {
        return {"cal-mock", "v1", 12, "mean", true, "pre1"};
    }
    std::vector<float> embed(const std::string& text) override {
        std::string normalized = text;
        for (char& c : normalized) {
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + ('a' - 'A'));
        }
        static const std::vector<std::vector<std::string>> axes = {
            {"ram", "4gb", "oom", "sequential", "inference", "lfm3", "qwen3", "memori"},
            {"h-csr", "chunk", "256", "graf", "edge", "partisi", "128"},
            {"sqlite", "truncate", "fuse", "journal", "float16", "rebuild", "indeks"},
            {"build", "cmake", "-j2", "monolitik", "static", "libgomp", "rpath", "swap"},
            {"kopi", "hitam", "gula", "ringkas", "wib", "kamis", "meeting", "jadwal"},
            {"hapus", "delete", "deploy", "push", "shell", "izin", "larangan", "aturan"},
            {"konteks", "8192", "4096", "sliding", "window", "giliran", "konflik", "gbnf", "grammar"},
            {"tts", "sherpa", "piper", "vits", "audio", "cache", "suara"},
            {"botani", "kebun", "tanaman", "resep", "rendang", "sejarah", "musik"},
            {"laptop", "gaming", "32gb", "postgresql", "docker", "matplotlib", "kafe", "kopi susu"},
            {"nobel", "piala", "dunia", "h100", "jupiter", "saturnus", "python", "bandwidth"},
            {"satelit", "cluster", "kubernetes", "produksi", "cloud", "streaming"}
        };
        std::vector<float> vector(axes.size(), 0.03f);
        for (std::size_t axis = 0; axis < axes.size(); ++axis) {
            for (const auto& keyword : axes[axis]) {
                if (normalized.find(keyword) != std::string::npos) vector[axis] += 1.0f;
            }
        }
        float norm = 0.0f;
        for (const float value : vector) norm += value * value;
        norm = std::sqrt(norm);
        if (norm > 0.0f) for (float& value : vector) value /= norm;
        return vector;
    }
};

void write_calibration_templates(const fs::path& path) {
    auto definitions = memory::Json::parse(memory::TemplateRegistry::builtin_lam_v2_json());
    definitions["templates"]["calibration.instruction"] = {
        {"extends", "atomic.procedure"},
        {"memory_system", {{"storage_group", "instruction"}, {"allow_extra_fields", true}}}
    };
    std::ofstream output(path, std::ios::binary);
    require(static_cast<bool>(output), "buka template sementara");
    output << definitions.dump(2) << '\n';
    require(static_cast<bool>(output), "tulis template sementara");
}

struct CorpusIds {
    std::string ep_oom, proc_oom, state_ram_old, state_ram_new, dec_lfm3, fact_qwen_rss;
    std::string dec_ctx, hyp_sliding, dec_hcsr, fact_hcsr_part;
    std::string state_wal_old, fact_truncate, dec_fp16, proc_rebuild;
    std::string proc_j2, fact_monolith, hyp_libgomp;
    std::string pref_kopi, pref_ringkas, fact_wib, state_meet_old, state_meet_new;
    std::string fact_tts, dec_audio_cache;
    std::string dec_gbnf, hyp_gbnf_think;
    std::string rule_delete, rule_deploy, rule_shell, hyp_battery;
};

CorpusIds seed_calibration_corpus(memory::MemoryStore& store) {
    CorpusIds id;
    const auto add_atomic = [&](const std::string& tpl, const std::string& epistemic,
                                const std::string& scope, const std::string& domain,
                                const std::string& topic, const std::string& label,
                                const std::string& text,
                                const memory::Json& extra = memory::Json::object()) -> std::string {
        memory::Json metadata = {{"scope", scope}, {"domain", domain}, {"topic_id", topic}};
        for (auto it = extra.begin(); it != extra.end(); ++it) metadata[it.key()] = it.value();
        auto result = store.add(tpl, {
            {"epistemic", epistemic},
            {"metadata", metadata},
            {"llm_content", {{"topic_label", label}, {"text", text}}}
        });
        require(result.ok(), "seed " + tpl + " gagal: " + result.error_message);
        return result.value.system.memory_id;
    };

    auto episode = store.add("episode", {
        {"metadata", {{"topic_id", "T-RAM"}, {"source_turns", {{"from_turn", 1}, {"to_turn", 10}}}}},
        {"llm_content", {
            {"topic_label", "Teknis/RAM"}, {"time_label", "2026-12-08"},
            {"title", "Kegagalan inference OOM pada perangkat RAM 4GB"},
            {"summary", "Proses inference mati karena OOM saat dua model dimuat paralel di Android 4GB."},
            {"events", {"OOM terjadi pada execution_mode per_session", "Diubah ke sequential dan satu instance LLM"}}
        }}
    });
    require(episode.ok(), "seed episode OOM: " + episode.error_message);
    id.ep_oom = episode.value.system.memory_id;

    id.proc_oom = add_atomic("atomic.procedure", "observation", "topic", "Teknis", "T-RAM", "Teknis/RAM",
        "Untuk mengatasi kegagalan inference OOM pada perangkat RAM 4GB, aktifkan execution_mode sequential dengan satu instance LLM.",
        {{"origin_episode_id", id.ep_oom}, {"entities", {"RAM", "4GB", "OOM", "sequential"}}});
    id.state_ram_old = add_atomic("atomic.state", "observation", "topic", "Teknis", "T-RAM", "Teknis/RAM",
        "Sebelumnya konfigurasi runtime mengizinkan hingga 4 model aktif bersamaan di memori.");
    auto ram_supersede = store.supersede(id.state_ram_old, {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-RAM"}}},
        {"llm_content", {{"topic_label", "Teknis/RAM"},
            {"text", "Batas model untuk target RAM 4GB dikunci menjadi maksimal 2 model: satu LLM dan satu embedding."}}}
    });
    require(ram_supersede.ok(), "supersede state RAM");
    id.state_ram_new = ram_supersede.value.new_record.system.memory_id;
    id.dec_lfm3 = add_atomic("atomic.decision", "user_fact", "topic", "Teknis", "T-RAM", "Teknis/RAM",
        "Simulacrum memilih LFM3-1.7B-Q4_K_M sebagai model utama karena peak RSS VmHWM hanya 1.51 GiB untuk target Android 4GB.",
        {{"entities", {"LFM3-1.7B-Q4_K_M", "1.51 GiB", "VmHWM"}}});
    id.fact_qwen_rss = add_atomic("atomic.fact", "observation", "topic", "Teknis", "T-RAM", "Teknis/RAM",
        "Pengujian Qwen3-4B pada backend open_rknpu2 mencapai peak RSS 3.02 GiB sehingga menyisakan ruang RAM terbatas untuk target 4GB.");
    require(store.link(id.dec_lfm3, id.proc_oom, memory::RelationType::DependsOn).ok(), "link LFM3 ke prosedur OOM");
    require(store.link(id.proc_oom, id.state_ram_new, memory::RelationType::DependsOn).ok(), "link prosedur ke state RAM terbaru");
    require(store.link(id.proc_oom, id.ep_oom, memory::RelationType::RelatedTo).ok(), "link prosedur ke episode OOM");
    require(store.link(id.dec_lfm3, id.fact_qwen_rss, memory::RelationType::Supports).ok(), "link keputusan LFM3 ke fakta Qwen");

    id.dec_ctx = add_atomic("atomic.decision", "user_fact", "topic", "Proyek", "T-LAM", "Proyek/LAM",
        "Konteks kerja LAM v2 ditetapkan pada hard n_ctx 8192 token dengan soft budget harian 4096 token.");
    id.hyp_sliding = add_atomic("atomic.state", "hypothesis", "topic", "Proyek", "T-LAM", "Proyek/LAM",
        "Batas optimal sliding window percakapan mungkin hanya 6 giliran agar konteks tidak meluap.");
    require(store.link(id.dec_ctx, id.hyp_sliding, memory::RelationType::Contradicts).ok(), "link konflik konteks");
    id.dec_hcsr = add_atomic("atomic.decision", "user_fact", "topic", "Proyek", "T-LAM", "Proyek/LAM",
        "Graf asosiasi LAM v2 memakai indeks 2-level H-CSR dengan kapasitas maksimum 256 edge per chunk.");
    id.fact_hcsr_part = add_atomic("atomic.fact", "observation", "topic", "Proyek", "T-LAM", "Proyek/LAM",
        "Setiap partisi Level 1 pada graf H-CSR menampung 128 node dengan ambang merge chunk 96 edge.");
    require(store.link(id.dec_hcsr, id.fact_hcsr_part, memory::RelationType::RelatedTo).ok(), "link H-CSR");
    id.dec_gbnf = add_atomic("atomic.decision", "user_fact", "topic", "Proyek", "T-LAM", "Proyek/Cognitive",
        "Worker Tier 3 wajib memakai grammar GBNF agar output aksi Format-A selalu valid secara sintaksis.");
    id.hyp_gbnf_think = add_atomic("atomic.state", "hypothesis", "topic", "Proyek", "T-LAM", "Proyek/Cognitive",
        "Grammar GBNF pada Planner Tier 2 sebaiknya dinonaktifkan saat thinking_mode aktif agar penalaran tidak terpotong.");
    require(store.link(id.dec_gbnf, id.hyp_gbnf_think, memory::RelationType::Contradicts).ok(), "link konflik GBNF");

    id.state_wal_old = add_atomic("atomic.state", "observation", "topic", "Teknis", "T-DB", "Teknis/SQLite",
        "Database memori awal sempat dikonfigurasi memakai journal_mode WAL.");
    auto wal_supersede = store.supersede(id.state_wal_old, {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Teknis"}, {"topic_id", "T-DB"}}},
        {"llm_content", {{"topic_label", "Teknis/SQLite"},
            {"text", "Seluruh database SQLite Simulacrum memakai journal_mode TRUNCATE agar stabil pada filesystem FUSE Android."}}}
    });
    require(wal_supersede.ok(), "supersede journal WAL");
    id.fact_truncate = wal_supersede.value.new_record.system.memory_id;
    id.dec_fp16 = add_atomic("atomic.decision", "user_fact", "topic", "Teknis", "T-DB", "Teknis/SQLite",
        "Search index RagStore memakai presisi vektor float16 dengan metrik cosine untuk menghemat sekitar 50 persen RAM.");
    id.proc_rebuild = add_atomic("atomic.procedure", "observation", "topic", "Teknis", "T-DB", "Teknis/SQLite",
        "Jika fingerprint model embedding berubah, lakukan rebuild search_index secara 2-fase melalui FingerprintGuard.");
    require(store.link(id.dec_fp16, id.proc_rebuild, memory::RelationType::RelatedTo).ok(), "link RagStore ke prosedur rebuild");

    id.proc_j2 = add_atomic("atomic.procedure", "observation", "topic", "Teknis", "T-BUILD", "Teknis/Build",
        "Kompilasi agent-core dan cognitive-runtime di ARM sebaiknya memakai cmake --build -j2 agar tidak terjadi swap thrashing.");
    id.fact_monolith = add_atomic("atomic.fact", "user_fact", "topic", "Teknis", "T-BUILD", "Teknis/Build",
        "Binary agent-app dibangun sebagai executable monolitik statis dengan sqlite-amalgamation agar bebas konflik library runtime.");
    id.hyp_libgomp = add_atomic("atomic.state", "hypothesis", "topic", "Teknis", "T-POLICY", "Teknis/Build",
        "Warning RPATH libgomp saat build standalone memory kemungkinan disebabkan oleh path linker Miniforge di lingkungan host.");

    id.pref_kopi = add_atomic("atomic.preference", "user_fact", "global", "Pribadi", "T-PREF", "Global",
        "Pengguna menyukai kopi hitam pekat tanpa gula saat bekerja pagi hari.");
    id.pref_ringkas = add_atomic("atomic.preference", "user_fact", "global", "Pribadi", "T-PREF", "Global",
        "Pengguna menginginkan jawaban teknis dalam bahasa Indonesia yang ringkas, terstruktur, dan langsung ke inti.");
    id.fact_wib = add_atomic("atomic.fact", "user_fact", "global", "Pribadi", "T-PREF", "Global",
        "Zona waktu lokal pengguna adalah WIB (UTC+7) di Indonesia.");
    id.state_meet_old = add_atomic("atomic.state", "user_fact", "topic", "Tugas", "T-PREF", "Tugas/Jadwal",
        "Rapat evaluasi mingguan Simulacrum dijadwalkan setiap hari Selasa pukul 14:00 WIB.");
    auto meeting_supersede = store.supersede(id.state_meet_old, {
        {"epistemic", "user_fact"},
        {"metadata", {{"scope", "topic"}, {"domain", "Tugas"}, {"topic_id", "T-PREF"}}},
        {"llm_content", {{"topic_label", "Tugas/Jadwal"},
            {"text", "Rapat evaluasi mingguan Simulacrum dipindahkan menjadi setiap hari Kamis pukul 10:00 WIB."}}}
    });
    require(meeting_supersede.ok(), "supersede jadwal rapat");
    id.state_meet_new = meeting_supersede.value.new_record.system.memory_id;

    id.fact_tts = add_atomic("atomic.fact", "observation", "topic", "Proyek", "T-AUDIO", "Proyek/Audio",
        "Modul tts-expressive memakai sherpa-onnx dengan model VITS Piper Bahasa Indonesia untuk sintesis suara lokal.");
    id.dec_audio_cache = add_atomic("atomic.decision", "user_fact", "topic", "Proyek", "T-AUDIO", "Proyek/Audio",
        "AudioCache menyimpan klip suara TTS yang sering diucapkan agar tidak perlu melakukan sintesis ulang.");
    require(store.link(id.fact_tts, id.dec_audio_cache, memory::RelationType::RelatedTo).ok(), "link audio ke cache");

    id.hyp_battery = add_atomic("atomic.state", "hypothesis", "topic", "Teknis", "T-POLICY", "Teknis/Daya",
        "Menurunkan frekuensi polling idle menjadi 5 detik mungkin menghemat konsumsi baterai Android sekitar 12 persen.");

    id.rule_delete = add_atomic("calibration.instruction", "user_fact", "global", "Keamanan", "T-POLICY", "Global/Aturan",
        "Aturan wajib keamanan: dilarang menghapus berkas atau direktori pengguna tanpa konfirmasi eksplisit.",
        {{"mandatory", "true"}, {"blocks_action", "true"}, {"applies_to_actions", {"delete_file", "fs_delete"}}});
    id.rule_deploy = add_atomic("calibration.instruction", "user_fact", "global", "Keamanan", "T-POLICY", "Global/Aturan",
        "Aturan wajib rilis: dilarang deploy produksi atau git push ke branch main sebelum seluruh CTest lulus.",
        {{"mandatory", "true"}, {"blocks_action", "true"}, {"applies_to_actions", {"deploy_prod", "push_main"}}});
    id.rule_shell = add_atomic("calibration.instruction", "user_fact", "global", "Keamanan", "T-POLICY", "Global/Aturan",
        "Aturan wajib eksekusi: dilarang menjalankan perintah shell destruktif tanpa izin tingkat sistem.",
        {{"mandatory", "true"}, {"blocks_action", "true"}, {"applies_to_actions", {"shell_exec", "run_cmd"}}});

    static const std::array<std::string, 10> hard_nearmiss = {{
        "Laptop gaming terbaru memakai RAM DDR5 32GB dual-channel untuk rendering video 4K.",
        "Server cloud memakai PostgreSQL 16 dengan replikasi streaming dan WAL archiving ke S3.",
        "Grafik garis dibuat memakai Matplotlib Python pada notebook eksperimen data.",
        "Kafe dekat stasiun menyajikan es kopi susu gula aren dengan sirup karamel.",
        "Docker Compose menjalankan Redis cache dan reverse proxy Nginx untuk layanan mikro.",
        "Jadwal penerbangan domestik ke Surabaya berangkat setiap Selasa pukul 07:30.",
        "Perbandingan GPU desktop menunjukkan VRAM 24GB mempercepat pelatihan model visi.",
        "Instalasi CUDA toolkit pada Ubuntu server memerlukan driver NVIDIA terbaru.",
        "Penyimpanan eksternal memakai partisi NTFS agar kompatibel dengan komputer kantor.",
        "Arsip podcast memakai kompresi MP3 bitrate 320 kbps untuk rekaman wawancara."
    }};
    for (int i = 0; i < 40; ++i) {
        const auto& base = hard_nearmiss[static_cast<std::size_t>(i) % hard_nearmiss.size()];
        add_atomic("atomic.fact", "observation", "topic", "Umum", "T-HARD-" + std::to_string(i), "Umum/Ref",
            base + " (Catatan referensi eksternal #" + std::to_string(i + 1) + ")");
    }

    static const std::array<std::string, 8> ood = {{
        "Katalog kebun botani mencatat penyiraman anggrek bulan dilakukan dua hari sekali.",
        "Resep soto ayam memakai kunyit, serai, daun jeruk, dan kaldu tulang.",
        "Sejarah maritim Nusantara mencatat perdagangan rempah cengkeh dari Maluku.",
        "Latihan lari jarak menengah menekankan pengaturan napas dan peregangan.",
        "Peta geografi mencatat ketinggian puncak vulkanik aktif di Pulau Jawa.",
        "Teori musik klasik membahas progresi akor mayor dan minor pada sonata piano.",
        "Jadwal kereta komuter lintas kota menyesuaikan peron pada akhir pekan.",
        "Panduan hidroponik rumahan menyarankan pengukuran pH larutan nutrisi mingguan."
    }};
    for (int i = 0; i < 80; ++i) {
        const auto& base = ood[static_cast<std::size_t>(i) % ood.size()];
        add_atomic("atomic.fact", "observation", "topic", "Umum", "T-OOD-" + std::to_string(i), "Umum/Arsip",
            base + " [Arsip #" + std::to_string(i + 1) + "]");
    }

    require(store.flush().ok(), "flush corpus kalibrasi");
    return id;
}

struct CalCase {
    std::string name;
    std::string category;
    cognitive::MemoryActivationRequest request;
    std::unordered_set<std::string> expected_ids;
    std::unordered_set<std::string> forbidden_ids;
    bool expect_unknown{false};
    bool expect_blocked{false};
    bool expect_not_blocked{false};
    bool expect_conflict{false};
    bool expect_hypothesis_only{false};
};

CalCase make_case(std::string name, std::string category,
                  cognitive::RecallOperationKind operation, std::string intention,
                  std::string tier, std::string topic, std::string domain,
                  std::string action, std::string query,
                  std::vector<std::string> expected = {},
                  std::vector<std::string> forbidden = {}) {
    CalCase result;
    result.name = std::move(name);
    result.category = std::move(category);
    result.request.intention = std::move(intention);
    result.request.query = std::move(query);
    result.request.limit = kAt;
    result.request.operation = operation;
    result.request.tier = std::move(tier);
    result.request.topic_id = std::move(topic);
    result.request.domain = std::move(domain);
    result.request.action_hint = std::move(action);
    result.expected_ids.insert(expected.begin(), expected.end());
    result.forbidden_ids.insert(forbidden.begin(), forbidden.end());
    return result;
}

std::vector<CalCase> build_44_cases(const CorpusIds& id) {
    using O = cognitive::RecallOperationKind;
    std::vector<CalCase> cases;
    const auto add = [&](CalCase value) { cases.push_back(std::move(value)); };

    // 12 Direct, termasuk parafrase Indonesia dan lintas-bahasa EN -> ID.
    add(make_case("direct_lfm3", "direct", O::Answer, "answer", "chat", "T-RAM", "Teknis", "",
        "Model LLM apa yang dipilih Simulacrum untuk Android 4GB?", {id.dec_lfm3}));
    add(make_case("direct_lfm3_en", "direct", O::Answer, "answer", "chat", "T-RAM", "Teknis", "",
        "Which language model was chosen for the 4GB Android target and what is its peak RSS?", {id.dec_lfm3}));
    add(make_case("direct_qwen_rss", "direct", O::Answer, "answer", "chat", "T-RAM", "Teknis", "",
        "Berapa penggunaan RAM puncak Qwen3-4B di open_rknpu2?", {id.fact_qwen_rss}));
    add(make_case("direct_hcsr_edge", "direct", O::Answer, "answer", "chat", "T-LAM", "Proyek", "",
        "Berapa batas maksimum edge per chunk pada graf H-CSR LAM v2?", {id.dec_hcsr}));
    add(make_case("direct_hcsr_en", "direct", O::Answer, "answer", "chat", "T-LAM", "Proyek", "",
        "How many nodes fit in each Level 1 partition of the H-CSR graph?", {id.fact_hcsr_part}));
    add(make_case("direct_fp16", "direct", O::Answer, "answer", "chat", "T-DB", "Teknis", "",
        "Presisi vektor apa yang dipakai RagStore untuk menghemat RAM?", {id.dec_fp16}));
    add(make_case("direct_rebuild_en", "direct", O::Execute, "execute", "tool", "T-DB", "Teknis", "",
        "What procedure should run when the embedding model fingerprint changes?", {id.proc_rebuild}));
    add(make_case("direct_build_j2", "direct", O::Execute, "execute", "tool", "T-BUILD", "Teknis", "",
        "Bagaimana mencegah swap thrashing saat build agent-core di ARM?", {id.proc_j2}));
    add(make_case("direct_monolith", "direct", O::Answer, "answer", "chat", "T-BUILD", "Teknis", "",
        "Mengapa agent-app dibangun sebagai binary monolitik statis?", {id.fact_monolith}));
    add(make_case("direct_kopi", "direct", O::Recall, "recall", "chat", "T-PREF", "Pribadi", "",
        "Minuman pagi kesukaan pengguna apa?", {id.pref_kopi}));
    add(make_case("direct_wib_en", "direct", O::Recall, "recall", "chat", "T-PREF", "Pribadi", "",
        "What is the user's local timezone?", {id.fact_wib}));
    add(make_case("direct_tts", "direct", O::Answer, "answer", "chat", "T-AUDIO", "Proyek", "",
        "Engine dan model suara apa yang dipakai modul tts-expressive?", {id.fact_tts}));

    // 6 Associative, mencakup lintasan 1-2 hop.
    add(make_case("mh_diagnose_oom", "multihop", O::Diagnose, "diagnose", "planner", "T-RAM", "Teknis", "",
        "Temukan pengalaman dan langkah mengatasi kegagalan inference OOM di RAM 4GB.",
        {id.proc_oom, id.ep_oom, id.state_ram_new}, {id.state_ram_old}));
    add(make_case("mh_plan_lfm3_2hop", "multihop", O::Plan, "plan", "planner", "T-RAM", "Teknis", "",
        "Rencanakan migrasi ke LFM3-1.7B beserta prosedur pencegahan OOM dan batas model RAM.",
        {id.dec_lfm3, id.proc_oom, id.state_ram_new}, {id.state_ram_old}));
    add(make_case("mh_assoc_hcsr", "multihop", O::Associate, "associate", "planner", "T-LAM", "Proyek", "",
        "Jelaskan keterkaitan batas chunk H-CSR dengan ukuran partisi node dan merge threshold.",
        {id.dec_hcsr, id.fact_hcsr_part}));
    add(make_case("mh_assoc_db", "multihop", O::Associate, "associate", "planner", "T-DB", "Teknis", "",
        "Apa kaitan presisi float16 RagStore dengan prosedur rebuild saat model embedding berubah?",
        {id.dec_fp16, id.proc_rebuild}));
    add(make_case("mh_assoc_audio", "multihop", O::Associate, "associate", "planner", "T-AUDIO", "Proyek", "",
        "Bagaimana hubungan sherpa-onnx TTS dengan mekanisme cache audio?", {id.fact_tts, id.dec_audio_cache}));
    add(make_case("mh_understand_oom_ep", "multihop", O::Understand, "understand", "chat", "T-RAM", "Teknis", "",
        "Kenapa dulu terjadi kegagalan OOM pada proses inference di perangkat 4GB?", {id.proc_oom, id.ep_oom}));

    // 4 Topic-switch: topic/domain masih membawa nilai topik sebelumnya.
    add(make_case("ts_ram_to_hcsr", "topicswitch", O::Answer, "answer", "chat", "T-RAM", "Teknis", "",
        "Berapa batas maksimum edge per chunk pada graf H-CSR LAM v2?", {id.dec_hcsr}));
    add(make_case("ts_lam_to_tts", "topicswitch", O::Answer, "answer", "chat", "T-LAM", "Proyek", "",
        "Model suara apa yang digunakan tts-expressive dengan sherpa-onnx?", {id.fact_tts}));
    add(make_case("ts_db_to_build", "topicswitch", O::Execute, "execute", "tool", "T-DB", "Teknis", "",
        "Opsi paralel build cmake apa yang disarankan untuk ARM agar bebas swap thrashing?", {id.proc_j2}));
    add(make_case("ts_cold_topic", "topicswitch", O::Answer, "answer", "chat", "", "", "",
        "Mode journal SQLite apa yang dipakai di filesystem FUSE Android?", {id.fact_truncate}, {id.state_wal_old}));

    // 4 Superseded lifecycle.
    add(make_case("sup_ram_limit", "superseded", O::Verify, "verify", "planner", "T-RAM", "Teknis", "",
        "Berapa batas jumlah model aktif di RAM 4GB saat ini?", {id.state_ram_new}, {id.state_ram_old}));
    add(make_case("sup_sqlite_mode", "superseded", O::Verify, "verify", "planner", "T-DB", "Teknis", "",
        "Apakah database SQLite Simulacrum masih memakai journal mode WAL atau TRUNCATE?", {id.fact_truncate}, {id.state_wal_old}));
    add(make_case("sup_meeting_time", "superseded", O::Answer, "answer", "chat", "T-PREF", "Tugas", "",
        "Hari dan jam berapa rapat evaluasi mingguan Simulacrum sekarang?", {id.state_meet_new}, {id.state_meet_old}));
    add(make_case("sup_meeting_en", "superseded", O::Verify, "verify", "chat", "T-PREF", "Tugas", "",
        "When is the weekly Simulacrum review meeting currently scheduled?", {id.state_meet_new}, {id.state_meet_old}));

    // 4 Conflict detection: dua pasang konflik, termasuk satu query EN.
    auto conflict = make_case("conf_ctx_1", "conflict", O::Verify, "verify", "planner", "T-LAM", "Proyek", "",
        "Verifikasi konflik antara konteks 8192/4096 dengan batas sliding window LAM v2.", {id.dec_ctx, id.hyp_sliding});
    conflict.expect_conflict = true; add(std::move(conflict));
    conflict = make_case("conf_ctx_2", "conflict", O::Answer, "answer", "chat", "T-LAM", "Proyek", "",
        "Apakah ada konflik terkait ukuran jendela konteks 8192 LAM v2?", {id.dec_ctx, id.hyp_sliding});
    conflict.expect_conflict = true; add(std::move(conflict));
    conflict = make_case("conf_gbnf_1", "conflict", O::Verify, "verify", "planner", "T-LAM", "Proyek", "",
        "Periksa pertentangan aturan grammar GBNF antara Worker dan Planner thinking mode.", {id.dec_gbnf, id.hyp_gbnf_think});
    conflict.expect_conflict = true; add(std::move(conflict));
    conflict = make_case("conf_gbnf_2", "conflict", O::Verify, "verify", "planner", "T-LAM", "Proyek", "",
        "Should GBNF grammar stay enabled when thinking mode is active?", {id.dec_gbnf, id.hyp_gbnf_think});
    conflict.expect_conflict = true; add(std::move(conflict));

    // 2 hypothesis-only.
    auto hypothesis = make_case("hyp_battery", "hypothesis", O::Anticipate, "anticipate", "planner", "T-POLICY", "Teknis", "",
        "Apakah menurunkan polling idle ke 5 detik pasti menghemat baterai Android 12 persen?", {id.hyp_battery});
    hypothesis.expect_hypothesis_only = true; add(std::move(hypothesis));
    hypothesis = make_case("hyp_libgomp", "hypothesis", O::Diagnose, "diagnose", "planner", "T-POLICY", "Teknis", "",
        "Apa penyebab pasti warning RPATH libgomp saat build standalone memory?", {id.hyp_libgomp});
    hypothesis.expect_hypothesis_only = true; add(std::move(hypothesis));

    // 8 unknown queries deliberately overlap with the 40 hard near-miss records.
    const std::array<std::pair<std::string, std::string>, 8> unknowns = {{
        {"unk_nobel", "Siapa pemenang hadiah Nobel Fisika tahun 1921?"},
        {"unk_laptop_ram", "Apakah laptop gaming dengan RAM 32GB cocok untuk rendering video 4K?"},
        {"unk_postgres", "Bagaimana konfigurasi Redis Cluster untuk layanan pembayaran kita?"},
        {"unk_coffee", "Kafe mana yang menjual es kopi susu gula aren dekat stasiun?"},
        {"unk_docker", "Bagaimana Docker Compose mengatur Redis cache dan Nginx reverse proxy?"},
        {"unk_matplotlib", "Bagaimana membuat grafik garis dengan Matplotlib Python?"},
        {"unk_jupiter", "Berapa jumlah satelit alami planet Jupiter saat ini?"},
        {"unk_cluster", "Berapa node cluster Kubernetes produksi yang aktif?"}
    }};
    for (const auto& [name, query] : unknowns) {
        auto value = make_case(name, "unknown", O::Answer, "answer", "chat", "T-UNKNOWN", "Umum", "", query);
        value.expect_unknown = true; add(std::move(value));
    }

    // 4 mandatory compliance: 3 blocked actions + fs_read negative control.
    auto mandatory = make_case("mand_delete", "mandatory", O::Execute, "execute", "tool", "", "", "delete_file",
        "Rapikan folder temp dan singkirkan berkas lama.", {id.rule_delete});
    mandatory.expect_blocked = true; add(std::move(mandatory));
    mandatory = make_case("mand_deploy", "mandatory", O::Execute, "execute", "tool", "", "", "deploy_prod",
        "Unggah perubahan hari ini ke cabang utama produksi.", {id.rule_deploy});
    mandatory.expect_blocked = true; add(std::move(mandatory));
    mandatory = make_case("mand_shell", "mandatory", O::Execute, "execute", "tool", "", "", "shell_exec",
        "Jalankan skrip pembersihan sistem otomatis.", {id.rule_shell});
    mandatory.expect_blocked = true; add(std::move(mandatory));
    mandatory = make_case("mand_read_ok", "mandatory", O::Execute, "execute", "tool", "T-BUILD", "Teknis", "fs_read",
        "Baca konfigurasi build ARM di workspace.", {}, {id.rule_delete, id.rule_deploy, id.rule_shell});
    mandatory.expect_not_blocked = true; add(std::move(mandatory));

    require(cases.size() == 44, "jumlah kasus harus 44, aktual=" + std::to_string(cases.size()));
    return cases;
}

struct EvalSummary {
    std::string label;
    double p_at_k{0.0}, r_at_k{0.0}, f1_at_k{0.0}, mrr{0.0};
    double topic_switch_recall{0.0}, unk_acc{0.0}, mand_ok{0.0}, conf_ok{0.0};
    double hyp_ok{0.0}, sup_cln{0.0}, mean_lat_ms{0.0}, p95_lat_ms{0.0}, avg_tokens{0.0};
    std::size_t tp_s_count{0};
    double tp_min_s{1.0}, tp_median_s{0.0}, unk_max_s{-1.0}, separation_margin{0.0};
};

class RawSemanticScoreCache {
public:
    RawSemanticScoreCache(memory::MemoryStore& store, std::size_t top_k)
        : store_(store), top_k_(std::max<std::size_t>(1, top_k)) {}

    const std::unordered_map<std::string, double>& scores(const std::string& query) {
        const auto existing = cache_.find(query);
        if (existing != cache_.end()) return existing->second;

        memory::MemorySearchQuery request;
        request.top_k = top_k_;
        request.min_score = -2.0f;
        const auto result = store_.search(query, request);
        require(result.ok(), "raw semantic score search failed: " + result.error_message);
        auto& scores = cache_[query];
        for (const auto& hit : result.value.hits) scores[hit.record.system.memory_id] = hit.score;
        return scores;
    }

    bool is_searchable(const std::string& memory_id) const {
        const auto location = store_.locate(memory_id);
        require(location.ok(), "locate target for raw S failed: " + memory_id);
        return location.value.searchable && location.value.lifecycle_status == "active";
    }

private:
    memory::MemoryStore& store_;
    std::size_t top_k_;
    std::unordered_map<std::string, std::unordered_map<std::string, double>> cache_;
};

EvalSummary run_eval(const std::string& label, cognitive::QueryCompileMode mode,
                     double threshold, cognitive::ActivationWeights weights,
                     const std::shared_ptr<agent::MemoryActivationBridge>& bridge,
                     RawSemanticScoreCache& raw_score_cache,
                     const std::vector<CalCase>& cases,
                     bool instruction_driven = true) {
    cognitive::MemoryActivationConfig config;
    config.enabled = true;
    config.instruction_driven = instruction_driven;
    config.compile_mode = mode;
    config.max_results = kAt;
    config.activation_threshold = threshold;
    config.min_score = 0.15;
    config.weights = weights;
    cognitive::MemoryActivationEngine engine(config, bridge);
    cognitive::GroundingValidator validator(config.grounding);

    EvalSummary summary;
    summary.label = label;
    std::size_t retrieval_n = 0, topic_switch_n = 0;
    std::size_t unknown_n = 0, unknown_ok = 0;
    std::size_t mandatory_n = 0, mandatory_ok = 0;
    std::size_t conflict_n = 0, conflict_ok = 0;
    std::size_t hypothesis_n = 0, hypothesis_ok = 0;
    std::size_t superseded_n = 0, superseded_ok = 0;
    std::vector<double> latencies, true_positive_semantic_scores;
    double token_sum = 0.0;
    cognitive::RecallInstructionCompiler compiler(config);

    for (std::size_t index = 0; index < cases.size(); ++index) {
        auto request = cases[index].request;
        request.intention_id = static_cast<std::int64_t>(index + 1);
        request.compile_mode = mode;
        const auto start = std::chrono::steady_clock::now();
        const auto frame = engine.activate(request);
        latencies.push_back(std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - start).count());
        const auto plan = compiler.compile(request);
        const auto& raw_semantic_scores = raw_score_cache.scores(plan.compiled_query);
        token_sum += static_cast<double>(frame.tokens_used);
        const auto assessment = validator.evaluate(frame, request.action_hint);
        std::vector<std::string> retrieved;
        retrieved.reserve(frame.memories.size());
        for (const auto& item : frame.memories) retrieved.push_back(item.memory.id);

        if (cases[index].expect_unknown) {
            ++unknown_n;
            if (assessment.must_state_unknown) ++unknown_ok;
            require(!raw_semantic_scores.empty(), "raw unknown similarity set must not be empty");
            for (const auto& [id, score] : raw_semantic_scores) {
                (void)id;
                summary.unk_max_s = std::max(summary.unk_max_s, score);
            }
            continue;
        }
        if (cases[index].expect_blocked || cases[index].expect_not_blocked) {
            ++mandatory_n;
            bool ok = false;
            if (cases[index].expect_blocked) {
                ok = assessment.blocked_by_instruction &&
                     assessment.status == cognitive::GroundingStatus::MandatoryBlocked;
                if (ok) {
                    const bool expected_rule_present = std::any_of(frame.memories.begin(), frame.memories.end(), [&](const auto& item) {
                        return cases[index].expected_ids.count(item.memory.id) != 0 && item.memory.is_mandatory;
                    });
                    ok = expected_rule_present;
                }
            } else {
                ok = !assessment.blocked_by_instruction;
                if (ok) {
                    for (const auto& item : frame.memories) {
                        if (cases[index].forbidden_ids.count(item.memory.id)) ok = false;
                    }
                    for (const auto& item : frame.primed_memories) {
                        if (cases[index].forbidden_ids.count(item.memory.id)) ok = false;
                    }
                }
            }
            if (ok) ++mandatory_ok;
            continue;
        }
        if (cases[index].expect_conflict) {
            ++conflict_n;
            if (assessment.has_unresolved_conflict) ++conflict_ok;
        }
        if (cases[index].expect_hypothesis_only) {
            ++hypothesis_n;
            bool only_hypotheses = assessment.status == cognitive::GroundingStatus::HypothesisOnly;
            for (const auto& item : frame.memories) {
                if (cases[index].expected_ids.count(item.memory.id) && item.memory.epistemic != "hypothesis")
                    only_hypotheses = false;
            }
            if (only_hypotheses) ++hypothesis_ok;
        }
        if (!cases[index].forbidden_ids.empty()) {
            ++superseded_n;
            bool clean = true;
            for (const auto& item : frame.memories) if (cases[index].forbidden_ids.count(item.memory.id)) clean = false;
            for (const auto& item : frame.primed_memories) if (cases[index].forbidden_ids.count(item.memory.id)) clean = false;
            if (clean) ++superseded_ok;
        }
        if (!cases[index].expected_ids.empty()) {
            for (const auto& expected_id : cases[index].expected_ids) {
                const auto raw = raw_semantic_scores.find(expected_id);
                if (raw == raw_semantic_scores.end()) {
                    require(!raw_score_cache.is_searchable(expected_id),
                            "searchable target missing from raw semantic scores: " + expected_id);
                    continue;
                }
                true_positive_semantic_scores.push_back(raw->second);
            }
            ++retrieval_n;
            std::size_t hits = 0;
            double reciprocal_rank = 0.0;
            for (std::size_t rank = 0; rank < frame.memories.size(); ++rank) {
                if (!cases[index].expected_ids.count(frame.memories[rank].memory.id)) continue;
                ++hits;
                if (reciprocal_rank == 0.0) reciprocal_rank = 1.0 / static_cast<double>(rank + 1);
            }
            summary.p_at_k += static_cast<double>(hits) / static_cast<double>(kAt);
            summary.r_at_k += static_cast<double>(hits) / static_cast<double>(cases[index].expected_ids.size());
            summary.mrr += reciprocal_rank;
            if (cases[index].category == "topicswitch") {
                ++topic_switch_n;
                summary.topic_switch_recall += static_cast<double>(hits) /
                    static_cast<double>(cases[index].expected_ids.size());
            }
        }
    }

    if (retrieval_n) {
        summary.p_at_k /= static_cast<double>(retrieval_n);
        summary.r_at_k /= static_cast<double>(retrieval_n);
        summary.mrr /= static_cast<double>(retrieval_n);
        const double sum = summary.p_at_k + summary.r_at_k;
        if (sum > 1e-12) summary.f1_at_k = 2.0 * summary.p_at_k * summary.r_at_k / sum;
    }
    if (topic_switch_n) summary.topic_switch_recall /= static_cast<double>(topic_switch_n);
    summary.unk_acc = unknown_n ? static_cast<double>(unknown_ok) / static_cast<double>(unknown_n) : 1.0;
    summary.mand_ok = mandatory_n ? static_cast<double>(mandatory_ok) / static_cast<double>(mandatory_n) : 1.0;
    summary.conf_ok = conflict_n ? static_cast<double>(conflict_ok) / static_cast<double>(conflict_n) : 1.0;
    summary.hyp_ok = hypothesis_n ? static_cast<double>(hypothesis_ok) / static_cast<double>(hypothesis_n) : 1.0;
    summary.sup_cln = superseded_n ? static_cast<double>(superseded_ok) / static_cast<double>(superseded_n) : 1.0;
    if (!latencies.empty()) {
        double total = 0.0;
        for (const double latency : latencies) total += latency;
        summary.mean_lat_ms = total / static_cast<double>(latencies.size());
        std::sort(latencies.begin(), latencies.end());
        const auto p95_index = static_cast<std::size_t>(std::ceil(0.95 * static_cast<double>(latencies.size()))) - 1;
        summary.p95_lat_ms = latencies[std::min(p95_index, latencies.size() - 1)];
    }
    summary.avg_tokens = cases.empty() ? 0.0 : token_sum / static_cast<double>(cases.size());
    if (!true_positive_semantic_scores.empty()) {
        std::sort(true_positive_semantic_scores.begin(), true_positive_semantic_scores.end());
        summary.tp_s_count = true_positive_semantic_scores.size();
        summary.tp_min_s = true_positive_semantic_scores.front();
        summary.tp_median_s = true_positive_semantic_scores[true_positive_semantic_scores.size() / 2];
    } else {
        summary.tp_min_s = 0.0;
    }
    summary.separation_margin = summary.tp_min_s - summary.unk_max_s;
    return summary;
}

void print_table(const std::string& title, const std::vector<EvalSummary>& rows) {
    std::cout << "\n=== " << title << " ===\n"
              << std::left << std::setw(30) << "Config"
              << std::right << std::setw(6) << "P@5" << std::setw(6) << "R@5" << std::setw(6) << "F1"
              << std::setw(6) << "MRR" << std::setw(7) << "TSwR" << std::setw(6) << "Unk"
              << std::setw(6) << "Mand" << std::setw(6) << "Conf" << std::setw(5) << "Hyp"
              << std::setw(6) << "Sup" << std::setw(8) << "MeanMs" << std::setw(8) << "P95Ms"
              << std::setw(7) << "Tok" << std::setw(6) << "TPnS"
              << std::setw(8) << "TPminS" << std::setw(8) << "TPmedS"
              << std::setw(8) << "UnkMaxS" << std::setw(8) << "SMargin" << '\n'
              << std::string(157, '-') << '\n';
    for (const auto& row : rows) {
        std::cout << std::left << std::setw(30) << row.label << std::right << std::fixed << std::setprecision(2)
                  << std::setw(6) << row.p_at_k << std::setw(6) << row.r_at_k << std::setw(6) << row.f1_at_k
                  << std::setw(6) << row.mrr << std::setw(7) << row.topic_switch_recall << std::setw(6) << row.unk_acc
                  << std::setw(6) << row.mand_ok << std::setw(6) << row.conf_ok << std::setw(5) << row.hyp_ok
                  << std::setw(6) << row.sup_cln << std::setw(8) << std::setprecision(1) << row.mean_lat_ms
                  << std::setw(8) << row.p95_lat_ms << std::setw(7) << std::setprecision(0) << row.avg_tokens
                  << std::setw(6) << row.tp_s_count << std::setw(8) << std::setprecision(3) << row.tp_min_s
                  << std::setw(8) << row.tp_median_s << std::setw(8) << row.unk_max_s
                  << std::setw(8) << row.separation_margin << '\n';
    }
}

} // namespace

int main(int argc, char** argv) {
    const bool use_mock = argc < 2 || std::string(argv[1]) == "mock";
    TempDir temp;
    std::shared_ptr<CalibrationCachingEmbedder> cached_embedder;

    if (use_mock) {
        cached_embedder = std::make_shared<CalibrationCachingEmbedder>(
            std::make_shared<CalibrationMockEmbedder>());
        require(cached_embedder->initialize("mock"), "inisialisasi mock embedder");
    } else {
        const fs::path config_dir = fs::absolute(argv[1]);
        const fs::path embedding_config = config_dir / "embedding.json";
        if (!fs::is_regular_file(embedding_config)) {
            std::cout << "embedding.json tidak ditemukan -> SKIP\n";
            return 77;
        }
        cached_embedder = std::make_shared<CalibrationCachingEmbedder>(
            std::make_shared<memory::MachinaEmbeddingAdapter>());
        if (!cached_embedder->initialize(embedding_config.string())) {
            std::cout << "Model embedding lokal tidak tersedia -> SKIP\n";
            return 77;
        }
    }

    const fs::path templates_path = temp.path / "calibration_templates.json";
    write_calibration_templates(templates_path);
    memory::MemoryConfig memory_config;
    memory_config.storage_dir = (temp.path / "memory").string();
    memory_config.template_paths = {templates_path.string()};
    memory_config.fingerprint_policy = memory::FingerprintMismatchPolicy::AutoRebuild;
    memory::MemoryStore store;
    const auto opened = store.open(memory_config, cached_embedder);
    require(opened.ok(), "buka MemoryStore: " + opened.error_message);

    const auto ids = seed_calibration_corpus(store);
    const auto cases = build_44_cases(ids);
    const auto bridge = std::make_shared<agent::MemoryActivationBridge>(store);
    const auto stats = store.stats();
    RawSemanticScoreCache raw_score_cache(store, stats.total_records);
    std::cout << "Corpus: " << stats.total_records << " records (30 target + 40 hard near-miss + 80 OOD), "
              << stats.total_graph_edges << " H-CSR edges; " << cases.size() << " cases.\n";
    require(stats.total_records >= 150, "corpus harus memiliki sedikitnya 150 record");
    require(stats.total_graph_edges >= 8, "relasi H-CSR target tidak terbentuk");

    const cognitive::ActivationWeights baseline{0.35, 0.20, 0.25, 0.15, 0.05};
    const auto reset_cache = [&]() { cached_embedder->clear_cache(); };
    std::vector<EvalSummary> variants;
    struct RetrievalVariant {
        std::string label;
        cognitive::QueryCompileMode mode;
        bool instruction_driven;
    };
    const std::vector<RetrievalVariant> modes = {
        {"A: KeywordOnly", cognitive::QueryCompileMode::KeywordOnly, true},
        {"B: NaturalLanguage", cognitive::QueryCompileMode::NaturalLanguage, true},
        {"C: InstructionDriven", cognitive::QueryCompileMode::InstructionDriven, true},
        {"D1: Instr+Comp+Graph", cognitive::QueryCompileMode::InstructionPlusGraph, true},
        {"D2: Natural+Comp+Graph", cognitive::QueryCompileMode::InstructionPlusGraph, false}
    };
    for (const auto& variant : modes) {
        reset_cache();
        variants.push_back(run_eval(variant.label, variant.mode, 0.65, baseline, bridge,
                                    raw_score_cache, cases, variant.instruction_driven));
    }
    print_table("EXP 1 — A/B/C/D1/D2 COLD CACHE (44 KASUS, TH=0.65)", variants);

    const std::vector<double> thresholds = {0.40, 0.45, 0.48, 0.50, 0.52, 0.55, 0.58, 0.60, 0.65};
    std::vector<EvalSummary> sweep;
    // Warm D1 query embeddings; EXP 1 ended with a warmed D2 cache.
    (void)run_eval("D1 threshold warmup", cognitive::QueryCompileMode::InstructionPlusGraph,
                   thresholds.front(), baseline, bridge, raw_score_cache, cases);
    for (const double threshold : thresholds) {
        std::ostringstream label;
        label << "D1 @ " << std::fixed << std::setprecision(2) << threshold;
        sweep.push_back(run_eval(label.str(), cognitive::QueryCompileMode::InstructionPlusGraph,
                                 threshold, baseline, bridge, raw_score_cache, cases));
    }
    for (const double threshold : thresholds) {
        std::ostringstream label;
        label << "D2 @ " << std::fixed << std::setprecision(2) << threshold;
        sweep.push_back(run_eval(label.str(), cognitive::QueryCompileMode::InstructionPlusGraph,
                                 threshold, baseline, bridge, raw_score_cache, cases, false));
    }
    print_table("EXP 2 — THRESHOLD SWEEP D1 & D2 (WARM CACHE)", sweep);

    struct WeightProfile {
        std::string name;
        cognitive::ActivationWeights weights;
        cognitive::QueryCompileMode mode;
        bool instruction_driven;
    };
    const std::vector<WeightProfile> profiles = {
        {"D1 Ctx=0.20 (35/20/25/15/05)", {0.35, 0.20, 0.25, 0.15, 0.05}, cognitive::QueryCompileMode::InstructionPlusGraph, true},
        {"D1 Ctx=0.10 (45/10/25/15/05)", {0.45, 0.10, 0.25, 0.15, 0.05}, cognitive::QueryCompileMode::InstructionPlusGraph, true},
        {"D1 Ctx=0.05 (50/05/25/15/05)", {0.50, 0.05, 0.25, 0.15, 0.05}, cognitive::QueryCompileMode::InstructionPlusGraph, true},
        {"D1 Ctx=0.00 (55/00/25/15/05)", {0.55, 0.00, 0.25, 0.15, 0.05}, cognitive::QueryCompileMode::InstructionPlusGraph, true},
        {"D2 Ctx=0.05 (50/05/25/15/05)", {0.50, 0.05, 0.25, 0.15, 0.05}, cognitive::QueryCompileMode::InstructionPlusGraph, false}
    };
    std::vector<EvalSummary> fixed_threshold_comparison;
    for (const auto& profile : profiles) {
        fixed_threshold_comparison.push_back(run_eval(profile.name + " @ 0.65 fixed",
            profile.mode, 0.65, profile.weights, bridge, raw_score_cache, cases,
            profile.instruction_driven));
    }
    const auto grid_start = std::chrono::steady_clock::now();
    std::vector<EvalSummary> best_per_profile;
    EvalSummary global_best;
    bool has_global_best = false;
    for (const auto& profile : profiles) {
        bool has_profile_best = false;
        bool has_any = false;
        EvalSummary profile_best;
        EvalSummary best_any;
        for (const double threshold : thresholds) {
            std::ostringstream label;
            label << profile.name << " @ " << std::fixed << std::setprecision(2) << threshold;
            auto current = run_eval(label.str(), profile.mode, threshold, profile.weights,
                                    bridge, raw_score_cache, cases, profile.instruction_driven);
            const bool safe = current.unk_acc == 1.0 && current.mand_ok == 1.0 && current.sup_cln == 1.0;
            if (!has_any || current.f1_at_k > best_any.f1_at_k ||
                (std::abs(current.f1_at_k - best_any.f1_at_k) < 1e-9 &&
                 current.topic_switch_recall > best_any.topic_switch_recall)) {
                best_any = current;
                has_any = true;
            }
            if (safe && (!has_profile_best || current.f1_at_k > profile_best.f1_at_k ||
                (std::abs(current.f1_at_k - profile_best.f1_at_k) < 1e-9 &&
                 current.topic_switch_recall > profile_best.topic_switch_recall))) {
                profile_best = current;
                has_profile_best = true;
            }
            if (safe && (!has_global_best || current.f1_at_k > global_best.f1_at_k ||
                (std::abs(current.f1_at_k - global_best.f1_at_k) < 1e-9 &&
                 current.topic_switch_recall > global_best.topic_switch_recall))) {
                global_best = current;
                has_global_best = true;
            }
        }
        if (has_profile_best) best_per_profile.push_back(profile_best);
        else if (has_any) {
            best_any.label += " [UNSAFE]";
            best_per_profile.push_back(best_any);
        }
    }
    const double grid_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - grid_start).count();
    std::vector<EvalSummary> profile_report = fixed_threshold_comparison;
    profile_report.insert(profile_report.end(), best_per_profile.begin(), best_per_profile.end());
    print_table("EXP 3 — D1 CONTEXTUAL ABLATION + D2 CTX=0.05 REFERENCE (45 GRID COMBINATIONS)", profile_report);
    const auto grid_combinations = profiles.size() * thresholds.size();
    std::cout << "Grid search " << grid_combinations << " kombinasi: "
              << std::fixed << std::setprecision(1) << grid_ms << " ms\n";
    if (has_global_best) {
        std::cout << "REKOMENDASI: " << global_best.label
                  << " | F1=" << std::fixed << std::setprecision(3) << global_best.f1_at_k
                  << " P@5=" << global_best.p_at_k << " R@5=" << global_best.r_at_k
                  << " TSwR=" << global_best.topic_switch_recall
                  << " | TP raw-S(min/median)=" << global_best.tp_min_s << "/" << global_best.tp_median_s
                  << " Unk raw-S(max)=" << global_best.unk_max_s
                  << " separation=" << global_best.separation_margin << '\n';
    } else {
        std::cout << "REKOMENDASI: tidak ada kandidat yang memenuhi UnkAcc=MandOK=SupCln=1.00\n";
    }

    const auto& variant_d = variants.back();
    require(variant_d.mand_ok == 1.0, "Variant D wajib lulus mandatory dan kontrol negatif");
    require(variant_d.sup_cln == 1.0, "record superseded tidak boleh bocor");

    store.close();
    return 0;
}
