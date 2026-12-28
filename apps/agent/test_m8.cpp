#include "thinking.hpp"
#include "objects.hpp"
#include "assistance_policy.hpp"
#include "machina/machina.hpp"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <numeric>
#include <sys/resource.h>
#include <thread>
#include <unistd.h>
#include <vector>

using namespace simulacrum;
using namespace agent;
using namespace consilium::behavior::detail;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
namespace v = consilium::voluntas;
using memoria::Json;
using Clock = std::chrono::steady_clock;

namespace {

void check(bool ok, const std::string& reason) {
    if (!ok) throw std::runtime_error("M8 gagal: " + reason);
}

struct Temp {
    fs::path dir = fs::temp_directory_path() / ("sim-m8-" + std::to_string(getpid()) + "-" +
        std::to_string(Clock::now().time_since_epoch().count()));
    Temp() { check(fs::create_directories(dir), "buat direktori uji"); }
    ~Temp() { std::error_code ec; fs::remove_all(dir, ec); }
};

double peak_rss_mib() {
    rusage u{};
    check(getrusage(RUSAGE_SELF, &u) == 0, "getrusage");
    return double(u.ru_maxrss) / 1024.0;
}

double cpu_time_ms() {
    rusage u{};
    check(getrusage(RUSAGE_SELF, &u) == 0, "getrusage");
    return (u.ru_utime.tv_sec + u.ru_stime.tv_sec) * 1000.0 +
           (u.ru_utime.tv_usec + u.ru_stime.tv_usec) / 1000.0;
}

std::string read_sysfs(const char* path) {
    std::ifstream in(path);
    std::string line;
    if (in && std::getline(in, line)) return line;
    return "n/a";
}

double median(std::vector<double> values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n % 2 ? values[n / 2] : 0.5 * (values[n / 2 - 1] + values[n / 2]);
}

template<class F>
void wait_for(F ready, const std::string& label, std::chrono::milliseconds limit = 8000ms) {
    const auto end = Clock::now() + limit;
    while (!ready()) {
        check(Clock::now() < end, "timeout: " + label);
        std::this_thread::sleep_for(5ms);
    }
}

persona::PersonaState lam_profile() {
    persona::PersonaState p{};
    p.personality.traits = {{"curiosity", 0.95}, {"warmth", 0.85}};
    return p;
}

Objects read_objects(const fs::path& root) {
    return Motivation((root / "behavior/drives.sqlite").string(), lam_profile()).objects();
}

Drives read_drives(const fs::path& root) {
    return Motivation((root / "behavior/drives.sqlite").string(), lam_profile()).evaluate();
}

std::vector<v::AgendaItem> list_agenda(v::SqliteAgendaStore& db, const std::string& session = {}) {
    v::AgendaFilter f;
    f.open_only = false;
    f.include_persistent = true;
    f.session_id = session;
    return db.list(f);
}

std::vector<v::AgendaItem> list_agenda(const fs::path& root, const std::string& session = {}) {
    v::SqliteAgendaStore db;
    check(db.open((root / "voluntas/agenda.sqlite").string()), "buka agenda Voluntas");
    return list_agenda(db, session);
}

std::string expected_topic_id(const std::string& tag) {
    memoria::MemoryRecord r;
    r.system.memory_id = "probe";
    r.system.created_at = 1;
    r.system.template_id = "atomic.fact";
    r.metadata["domain"] = "explicit-user-note";
    r.llm_content["text"] = "[" + tag + "] pertanyaan?";
    return Objects::project(r, true).value().id;
}

void assert_no_leak(const Turn& turn, const std::string& reply, const std::string& secret_focus) {
    for (const auto& msg : turn.speaker.messages) {
        check(msg.content.find("tool_call") == std::string::npos, "kebocoran tool_call di konteks Speaker");
        if (!secret_focus.empty())
            check(msg.content.find(secret_focus) == std::string::npos, "kebocoran fokus privat ke konteks Speaker");
    }
    check(reply.find("tool_call") == std::string::npos, "kebocoran tool_call di keluaran Speaker");
    check(reply.find("{\"type\"") == std::string::npos, "kebocoran amplop JSON di keluaran Speaker");
    if (!secret_focus.empty())
        check(reply.find(secret_focus) == std::string::npos, "kebocoran fokus privat ke keluaran Speaker");
}

struct Metrics {
    bool live = false;
    double cold_load_ms = 0;
    std::vector<double> speaker_warm_first_ms;
    std::vector<double> speaker_warm_total_ms;
    double speaker_recovery_first_ms = -1;
    double speaker_recovery_total_ms = -1;
    double thinking_abort_return_ms = -1;
    std::vector<double> thinking_step_ms;
    double rss_after_setup_mib = 0;
    double rss_after_scenarios_mib = 0;
    double rss_after_long_mib = 0;
    int idle_generate_calls = 0;
    double idle_window_ms = 0;
    double idle_cpu_ms = 0;
    std::string npu_governor;
    std::string npu_cur_freq;
    std::string npu_load;
    size_t agenda_after_s4_total = 0;
    size_t agenda_after_long_total = 0;
    size_t agenda_after_long_open = 0;
    size_t agenda_thinking_rows = 0;
    size_t agenda_assist_rows = 0;
    uintmax_t agenda_db_bytes = 0;
    size_t registry_rows = 0;
    size_t registry_json_bytes = 0;
    int long_turns = 0;
};

struct Backend {
    bool live = false;
    machina::Machina engine;
    machina::ModelConfig model;
    std::atomic<int> generate_calls{0};
    std::atomic<bool> counting_idle{false};
    std::atomic<int> idle_calls{0};

    void init(bool is_live, const std::string& runtime_path) {
        live = is_live;
        if (!live) return;
        model = machina::load_model_config("config/llm.machina.json");
        auto env = machina::load_machina_config(runtime_path);
        engine.configure(machina::ConfigSource<machina::MachinaConfig>(env));
        auto t0 = Clock::now();
        engine.preload(machina::ConfigSource<machina::ModelConfig>(model));
        preload_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    }

    double preload_ms = 0;

    struct CallResult {
        std::string text;
        double first_ms = -1;
        double total_ms = 0;
        double abort_return_ms = -1;
        machina::FinishReason finish = machina::FinishReason::EOG;
    };

    CallResult run_live(machina::GenerateRequest req,
                        const std::function<void()>& on_first_token = {}) {
        ++generate_calls;
        if (counting_idle.load()) ++idle_calls;
        CallResult out;
        auto start = Clock::now();
        auto elapsed = [&] { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); };
        double abort_mark = -1;
        auto prev_cb = req.on_event;
        req.on_event = [&](const machina::GenerateEvent& ev) {
            if (prev_cb) prev_cb(ev);
            if (auto p = std::get_if<machina::TextDeltaData>(&ev.payload); p && !p->text.empty()) {
                if (out.first_ms < 0) {
                    out.first_ms = elapsed();
                    if (on_first_token) on_first_token();
                }
                if (req.abort_signal && req.abort_signal->load() && abort_mark < 0)
                    abort_mark = elapsed();
            }
        };
        auto res = engine.generate(machina::ConfigSource<machina::ModelConfig>(model), req);
        out.total_ms = elapsed();
        if (abort_mark >= 0) out.abort_return_ms = out.total_ms - abort_mark;
        out.finish = res.value.finish_reason;
        if (req.abort_signal && req.abort_signal->load()) {
            if (out.abort_return_ms < 0) out.abort_return_ms = out.total_ms - std::max(0.0, out.first_ms);
            return out;
        }
        check(res.ok(), "inferensi RK3588 gagal: " + res.error_message);
        const auto* txt = res.value.as_text();
        check(txt && (res.value.finish_reason == machina::FinishReason::EOG ||
                      res.value.finish_reason == machina::FinishReason::StopString),
              "keluaran RK3588 tidak lengkap");
        out.text = txt->text;
        return out;
    }

    void shutdown() {
        if (live) engine.shutdown();
    }
};

ThinkingLoop::Clocks sim_quiet_clocks() {
    return {{}, {}, [t = int64_t{0}]() mutable { auto was = t; t += 60000; return was; }};
}

} // namespace

int main(int argc, char** argv) try {
    const bool live = (argc == 2 && std::string(argv[1]) == "--live");
    if (argc > 2 || (argc == 2 && !live)) {
        std::cerr << "Penggunaan: agent-m8-tests [--live]\n";
        return 2;
    }

    Temp tmp;
    const fs::path root = tmp.dir / "main";
    const fs::path changed_root = tmp.dir / "changed";
    check(fs::create_directory(root), "buat direktori main");

    Metrics metrics;
    metrics.live = live;
    const std::string id_a = expected_topic_id("irigasi");
    const std::string id_b = expected_topic_id("daya");
    const std::string note_a = "[irigasi] Bagaimana mengatur jadwal penyiraman anggrek otomatis?";
    const std::string note_b = "[daya] Berapa kapasitas panel surya untuk sensor kebun?";

    Backend backend;
    {
        Conversation probe_conv(root.string());
        backend.init(live, probe_conv.runtime());
        metrics.cold_load_ms = backend.preload_ms;
    }
    metrics.rss_after_setup_mib = peak_rss_mib();

    std::string last_speaker_raw;
    auto speaker_reply_for = [&](const std::string& input, const machina::GenerateRequest& req,
                                 bool is_recovery = false) -> std::string {
        if (live) {
            auto r = backend.run_live(req);
            last_speaker_raw = r.text;
            if (is_recovery) {
                metrics.speaker_recovery_first_ms = r.first_ms;
                metrics.speaker_recovery_total_ms = r.total_ms;
            } else {
                metrics.speaker_warm_first_ms.push_back(r.first_ms);
                metrics.speaker_warm_total_ms.push_back(r.total_ms);
            }
            return r.text;
        }
        ++backend.generate_calls;
        if (backend.counting_idle.load()) ++backend.idle_calls;
        auto t0 = Clock::now();
        std::this_thread::sleep_for(2ms);
        double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        if (is_recovery) {
            metrics.speaker_recovery_first_ms = ms;
            metrics.speaker_recovery_total_ms = ms;
        } else {
            metrics.speaker_warm_first_ms.push_back(ms);
            metrics.speaker_warm_total_ms.push_back(ms);
        }
        if (input.find("halo") != std::string::npos || input.find("Halo") != std::string::npos)
            return R"({"type":"public","text":"Halo! Ada yang bisa dibantu?"})";
        if (input.find("bandingkan") != std::string::npos)
            return R"({"type":"public","text":"Pilihan otomatis berbasis sensor lebih hemat air."})";
        return R"({"type":"public","text":"Baik, catatan sudah saya terima."})";
    };

    // =========================================================================
    // SKENARIO 1: Pengguna menceritakan proyek dengan dua pertanyaan.
    // Memoria menyimpan pengalaman, Behavior membentuk objek terkait.
    // =========================================================================
    std::string chosen_object_id = id_a;
    std::string second_object_id = id_b;
    std::string secret_focus;
    Drives drives_after_s1{};

    {
        Conversation conv(root.string());
        // Seed Note B dahulu, lalu jeda kecil, lalu Note A agar A menempati peringkat #1 (tie-break created).
        auto send_turn = [&](const std::string& text) {
            ThinkingLoop loop(conv, 4096, [&](const auto&) -> std::string {
                throw std::runtime_error("Thinking tidak boleh berjalan saat turn sinkron catatan.");
            }, {{}, {}, [] { return int64_t{0}; }});
            auto turn = conv.begin(text, 4096);
            auto reply = loop.respond(turn, [&](const auto& req) { return speaker_reply_for(text, req); });
            assert_no_leak(turn, reply, "");
            conv.acknowledge(turn.event, reply, true);
            conv.acknowledge(turn.event, reply, true); // Uji deduplikasi acknowledge
        };
        send_turn("Catat: " + note_b);
        std::this_thread::sleep_for(5ms);
        send_turn("Catat: " + note_a);

        auto counts = conv.memory().stats().count_by_sector;
        check(counts["episode"] == 2 && counts["fact"] == 2,
              "S1: episode/fact tidak sesuai (" + std::to_string(counts["episode"]) + "/" +
              std::to_string(counts["fact"]) + ")");
    }
    {
        auto reg = read_objects(root);
        check(reg.rows.size() == 2, "S1: jumlah objek motivasi harus 2");
        check(reg.rows.count(id_a) && reg.rows.count(id_b), "S1: ID objek topik tidak sesuai");
        const auto& oa = reg.rows.at(id_a);
        const auto& ob = reg.rows.at(id_b);
        check(oa.question && ob.question && oa.salience == 1.0 && ob.salience == 1.0,
              "S1: salience/question objek tidak sesuai");
        check(oa.fulfilled.at("social") == 1.0 && ob.fulfilled.at("social") == 1.0 &&
              oa.fulfilled.at("curiosity") == 0.0 && ob.fulfilled.at("curiosity") == 0.0,
              "S1: status pemenuhan awal objek tidak sesuai");
        const auto dumped = Json(reg).dump();
        check(dumped.find("anggrek") == std::string::npos && dumped.find("surya") == std::string::npos &&
              dumped.find("irigasi") == std::string::npos && dumped.find("daya") == std::string::npos,
              "S1: isi Memoria tersalin ke object_registry");
        drives_after_s1 = read_drives(root);
        check(drives_after_s1.curiosity >= 0.99 && drives_after_s1.social < 0.60,
              "S1: drive global tidak merefleksikan catatan & episode");
    }
    std::cout << "PASS M8.1 pengalaman & objek motivasi\n";

    // =========================================================================
    // SKENARIO 2: Saat diam Thinking memilih fokus A; sapaan ditangani Speaker;
    // pertanyaan kompleks memicu bantuan Consilium dan mempertahankan checkpoint A.
    // =========================================================================
    {
        Conversation conv(root.string());
        // Buka koneksi pemeriksa sebelum worker aktif agar tidak bentrok dengan PRAGMA/DDL open().
        v::SqliteAgendaStore inspect_db;
        check(inspect_db.open((root / "voluntas/agenda.sqlite").string()), "buka pemeriksa agenda Voluntas");
        std::atomic<int> think_calls{0};
        std::atomic<int> step2_entries{0};
        std::atomic<bool> saw_abort{false};
        std::atomic<int> assist_calls{0};
        std::atomic<bool> hold_step2{true};

        ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const bool is_assist = !chat.tools.empty() &&
                (chat.tools[0].name == "recall" || chat.tools[0].name == "report_result") &&
                chat.messages.front().content.find("Laporkan kesimpulan ringkas") != std::string::npos;

            if (is_assist) {
                const int n = ++assist_calls;
                if (live) {
                    auto r = backend.run_live(req);
                    metrics.thinking_step_ms.push_back(r.total_ms);
                    return r.text;
                }
                ++backend.generate_calls;
                if (n == 1)
                    return R"(<tool_call>{"name":"recall","arguments":{"query":"anggrek"}}</tool_call>)";
                return R"(<tool_call>{"name":"report_result","arguments":{"text":"Penyiraman otomatis lebih konsisten memakai sensor kelembapan."}}</tool_call>)";
            }

            const int step = ++think_calls;
            if (step == 1) {
                if (live) {
                    auto r = backend.run_live(req);
                    metrics.thinking_step_ms.push_back(r.total_ms);
                    return r.text;
                }
                ++backend.generate_calls;
                return R"(<tool_call>{"name":"choose_focus","arguments":{"first":1,"second":0,"topic":"Jadwal penyiraman anggrek otomatis"}}</tool_call>)";
            }

            // Langkah 2 (report_result): tahan/batalkan saat Speaker menyela agar checkpoint 1/2 teruji.
            if (live) {
                auto abort_start = Clock::now();
                std::atomic<bool> marked{false};
                auto r = backend.run_live(req, [&] {
                    ++step2_entries;
                    // Tunggu sinyal batal dari SpeakerSlot saat token pertama tiba.
                    while (!req.abort_signal->load() && hold_step2.load())
                        std::this_thread::sleep_for(2ms);
                    if (req.abort_signal->load() && !marked.exchange(true))
                        abort_start = Clock::now();
                });
                if (req.abort_signal->load()) {
                    saw_abort.store(true);
                    const double ret_ms = std::chrono::duration<double, std::milli>(Clock::now() - abort_start).count();
                    if (metrics.thinking_abort_return_ms < 0) metrics.thinking_abort_return_ms = ret_ms;
                    return "FRAGMEN-BATAL";
                }
                return r.text;
            }

            ++backend.generate_calls;
            ++step2_entries;
            auto t_abort = Clock::now();
            wait_for([&] { return req.abort_signal->load(); }, "abort langkah 2 Thinking");
            t_abort = Clock::now();
            saw_abort.store(true);
            if (metrics.thinking_abort_return_ms < 0)
                metrics.thinking_abort_return_ms = std::chrono::duration<double, std::milli>(Clock::now() - t_abort).count();
            return "FRAGMEN-BATAL";
        }, sim_quiet_clocks());

        // Tunggu sampai langkah 1 (choose_focus) selesai dan langkah 2 sedang berjalan.
        wait_for([&] { return step2_entries.load() >= 1; }, "Thinking masuk langkah 2", live ? 300000ms : 8000ms);

        // 2a. Sapaan ditangani langsung oleh Speaker tanpa menghilangkan fokus A.
        {
            auto turn = conv.begin("halo", 4096);
            check(turn.stimulated && !turn.intents.empty() && turn.intents.front() == "chat.chitchat",
                  "S2: sapaan harus terdeteksi chat.chitchat dan memicu stimulus");
            auto reply = loop.respond(turn, [&](const auto& req) {
                return speaker_reply_for("halo", req, true);
            });
            // Cek status checkpoint A selama/tepat sesudah sapaan.
            auto items = list_agenda(inspect_db, "lam-thinking");
            check(items.size() == 1 && !items[0].paused && items[0].status == v::IntentionStatus::Active,
                  "S2: aktivitas A harus tetap Active 1/2 saat sapaan");
            auto cp = Json::parse(items[0].payload);
            secret_focus = cp.at("focus").get<std::string>();
            check(cp.at("results").size() == 1 && cp.at("refs").size() >= 1, "S2: checkpoint A harus 1/2");
            assert_no_leak(turn, reply, secret_focus);
            conv.acknowledge(turn.event, reply, true);
            check(list_agenda(inspect_db, consilium::detail::AssistancePolicy::session).empty(),
                  "S2: sapaan tidak boleh membuat tugas bantuan");
        }
        check(saw_abort.load(), "S2: Thinking harus menerima pembatalan kooperatif saat sapaan");

        // 2b. Pertanyaan kompleks memicu bantuan Consilium dan menjaga checkpoint A.
        wait_for([&] { return step2_entries.load() >= 2; }, "Thinking lanjut setelah sapaan", live ? 300000ms : 8000ms);
        {
            const std::string complex_q = "bandingkan dua usulan ini dan pilih satu";
            auto turn = conv.begin(complex_q, 4096);
            auto reply = loop.respond(turn, [&](const auto& req) {
                return speaker_reply_for(complex_q, req, false);
            });
            assert_no_leak(turn, reply, secret_focus);
            conv.acknowledge(turn.event, reply, true);
            auto assists = list_agenda(inspect_db, consilium::detail::AssistancePolicy::session);
            check(assists.size() == 1 && assists[0].status == v::IntentionStatus::Completed,
                  "S2: pertanyaan kompleks harus menyelesaikan 1 tugas bantuan di Voluntas");
        }

        // Hentikan aplikasi tepat ketika A masih di checkpoint 1/2 (destruktor ThinkingLoop mengirim abort).
    }

    // Periksa checkpoint A tersimpan bersih tanpa FRAGMEN-BATAL.
    {
        auto items = list_agenda(root, "lam-thinking");
        check(items.size() == 1, "S2: harus ada 1 tugas spontan A");
        check(items[0].payload.find("FRAGMEN-BATAL") == std::string::npos, "S2: fragmen batal masuk checkpoint");
        auto cp = Json::parse(items[0].payload);
        check(cp.at("results").size() == 1 && cp.at("remaining_steps") == 1, "S2: A harus tersimpan di 1/2");
        // Identifikasi objek mana yang dipilih (penting untuk mode live jika model memilih 1 atau 2).
        std::vector<std::string> selected_objs;
        for (const auto& c : cp.at("candidates")) {
            if (cp.at("refs").contains(c.at("id").get<std::string>()))
                selected_objs.push_back(c.at("object").get<std::string>());
        }
        check(!selected_objs.empty(), "S2: minimal satu objek terpilih");
        chosen_object_id = selected_objs.front();
        second_object_id = (chosen_object_id == id_a) ? id_b : id_a;
        std::cout << "PASS M8.2 fokus A (" << secret_focus << ", refs=" << cp.at("refs").size()
                  << "), sapaan Speaker, bantuan Consilium, checkpoint 1/2\n";
    }

    // Klon direktori penyimpanan pada kondisi checkpoint 1/2 untuk cabang 3B (bukti berubah).
    fs::copy(root, changed_root, fs::copy_options::recursive);
    // Hapus file lock lama di salinan bila ada agar tidak membingungkan.
    std::error_code ec;
    fs::remove(changed_root / "voluntas/agent.lock", ec);

    // =========================================================================
    // SKENARIO 3B: Ulangi restart dengan bukti berubah -> keputusan harus berubah (blocked).
    // =========================================================================
    {
        auto items = list_agenda(changed_root, "lam-thinking");
        const auto task_a_id = items[0].id;
        auto cp = Json::parse(items[0].payload);
        std::string ref_id;
        for (const auto& c : cp.at("candidates")) {
            if (c.at("object") == chosen_object_id && cp.at("refs").contains(c.at("id").get<std::string>())) {
                ref_id = c.at("id").get<std::string>();
                break;
            }
        }
        check(!ref_id.empty(), "S3B: referensi objek terpilih tidak ditemukan");
        {
            memoria::MemoriaStore store;
            auto cfg = memoria::load_memoria_config("config/memory.json");
            cfg.storage_dir = changed_root.string();
            check(store.open(cfg).ok(), "S3B: buka Memoria salinan");
            auto rec = store.get(ref_id);
            check(rec.ok(), "S3B: baca catatan A");
            rec.value.llm_content["text"] = "[irigasi] Jadwal penyiraman sudah diubah menjadi manual total.";
            check(store.overwrite(ref_id, Json{{"metadata", rec.value.metadata},
                                               {"llm_content", rec.value.llm_content}}).ok(),
                  "S3B: ubah catatan A");
            check(store.flush().ok(), "S3B: flush Memoria salinan");
        }
        Conversation conv(changed_root.string());
        std::atomic<int> calls_on_changed{0};
        ThinkingLoop loop(conv, 4096, [&](const auto&) -> std::string {
            ++calls_on_changed;
            return "";
        }, {{}, {}, [] { return int64_t{0}; }});
        std::this_thread::sleep_for(60ms);
        const auto st = loop.status();
        check(st.find("#" + std::to_string(task_a_id) + " blocked 1/2 spontaneous changed_evidence") != std::string::npos,
              "S3B: tugas A dengan bukti berubah harus blocked changed_evidence, status: " + st);
        check(calls_on_changed.load() == 0, "S3B: tidak boleh melanjutkan tugas A pada bukti berubah");
        auto reg_changed = read_objects(changed_root);
        check(reg_changed.rows.at(chosen_object_id).blocked,
              "S3B: objek dengan bukti berubah harus ditandai blocked di registry");
    }
    std::cout << "PASS M8.3B bukti berubah mengubah keputusan menjadi blocked\n";

    // =========================================================================
    // SKENARIO 3A & 4: Restart dengan bukti relevan -> lanjutkan A dan selesaikan.
    // Verifikasi pemenuhan lokal, perubahan drive global, dan kelangsungan pertanyaan kedua.
    // =========================================================================
    const Drives drives_before_s4 = read_drives(root);
    size_t refs_in_completed_a = 0;
    {
        Conversation conv(root.string());
        std::atomic<int> resume_calls{0};
        ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(!chat.tools.empty() && chat.tools[0].name == "report_result",
                  "S3A: pemulihan harus langsung ke report_result tanpa mengulang choose_focus");
            ++resume_calls;
            if (live) {
                auto r = backend.run_live(req);
                metrics.thinking_step_ms.push_back(r.total_ms);
                return r.text;
            }
            ++backend.generate_calls;
            std::this_thread::sleep_for(15ms);
            return R"(<tool_call>{"name":"report_result","arguments":{"association":"Jadwal penyiraman anggrek dapat dikendalikan otomatis memakai ambang kelembapan tanah.","communication":"Mau saya bantu atur jadwalnya?"}}</tool_call>)";
        }, sim_quiet_clocks());

        wait_for([&] { return loop.status().find("completed 2/2") != std::string::npos; },
                 "S3A: penyelesaian A sesudah restart", live ? 300000ms : 8000ms);
        check(resume_calls.load() == 1, "S3A: pemulihan harus tepat 1 inferensi langkah kedua");
        auto counts = conv.memory().stats().count_by_sector;
        check(counts["fact"] == 2 && counts["episode"] == 4,
              "S4: Thinking tidak boleh menambah fact atau episode tak sah");
    }

    {
        auto items = list_agenda(root, "lam-thinking");
        check(items.size() == 1 && items[0].status == v::IntentionStatus::Completed,
              "S4: tugas A harus Completed");
        auto cp = Json::parse(items[0].payload);
        refs_in_completed_a = cp.at("refs").size();
        check(cp.contains("drive_event"), "S4: laporan explore terverifikasi harus membawa drive_event");
        if (cp.contains("proposals") && cp.at("proposals").contains("communication"))
            check(cp.value("communication_allowed", true) == false,
                  "S4: usulan komunikasi tidak boleh diizinkan secara otomatis");

        auto reg = read_objects(root);
        const auto& oa = reg.rows.at(chosen_object_id);
        check(oa.fulfilled.at("curiosity") == 1.0 && !oa.question && oa.reports == 1 &&
              std::abs(oa.habituation - 0.5) < 1e-9 && oa.activity == items[0].id,
              "S4: pemenuhan lokal objek A tidak sesuai");

        const Drives drives_after_s4 = read_drives(root);
        check(drives_after_s4.curiosity < drives_before_s4.curiosity - 0.10,
              "S4: curiosity global harus turun setelah eksplorasi terverifikasi (" +
              std::to_string(drives_before_s4.curiosity) + " -> " + std::to_string(drives_after_s4.curiosity) + ")");
        check(drives_after_s4.rest > drives_before_s4.rest,
              "S4: rest drive harus meningkat akibat durasi aktif Thinking");

        // Jika model live menggabungkan kedua objek sekaligus, catat dengan jujur dan uji
        // kelangsungan objek B tambahan; jika hanya 1 objek (deterministic atau live 1-objek),
        // B asli harus tetap terbuka dan menjadi kandidat teratas.
        if (refs_in_completed_a == 1) {
            const auto& ob = reg.rows.at(second_object_id);
            check(!ob.closed() && ob.question && ob.fulfilled.at("curiosity") == 0.0 && ob.activity == 0,
                  "S4: penyelesaian A tidak boleh menutup pertanyaan kedua B");
            auto ranked = reg.rank(drives_after_s4);
            check(!ranked.empty() && ranked.front().id == second_object_id,
                  "S4: pertanyaan kedua B harus menjadi kandidat teratas berikutnya");
        } else {
            // Mode live memilih menggabungkan keduanya; pastikan kedua objek mencatat peer saling silang.
            const auto& ob = reg.rows.at(second_object_id);
            check(oa.peer == second_object_id && ob.peer == chosen_object_id,
                  "S4: kombinasi dua objek harus mencatat peer timbal balik");
            // Tambahkan pertanyaan lanjutan pada B untuk memverifikasi kelangsungan terpisah.
            {
                Conversation conv(root.string());
                auto turn = conv.begin("Catat: [daya] Apakah panel 20W cukup saat musim hujan?", 4096);
                conv.acknowledge(turn.event, "Baik, dicatat.", true);
            }
            auto reopened = read_objects(root);
            check(reopened.rows.size() == 2 && reopened.rows.at(second_object_id).question &&
                  reopened.rows.at(second_object_id).fulfilled.at("curiosity") == 0.0 &&
                  !reopened.rows.at(chosen_object_id).question &&
                  reopened.rows.at(chosen_object_id).fulfilled.at("curiosity") == 1.0,
                  "S4: bukti baru pada B harus mengaktifkan B tanpa menduplikasi atau membuka A");
        }

        // Uji idempotensi replay: restart ulang tidak mengulang efek drive maupun reports.
        const Drives drives_before_replay = read_drives(root);
        {
            Conversation conv(root.string());
            std::atomic<int> replay_calls{0};
            ThinkingLoop loop(conv, 4096, [&](const auto&) -> std::string {
                ++replay_calls;
                return "";
            }, {{}, {}, [] { return int64_t{0}; }});
            std::this_thread::sleep_for(40ms);
            check(replay_calls.load() == 0, "S4: replay tidak boleh memicu inferensi");
        }
        auto reg_replay = read_objects(root);
        auto drives_replay = read_drives(root);
        check(reg_replay.rows.at(chosen_object_id).reports == oa.reports &&
              std::abs(drives_replay.curiosity - drives_before_replay.curiosity) < 0.01,
              "S4: restart ulang tidak boleh menggandakan efek");
    }
    metrics.rss_after_scenarios_mib = peak_rss_mib();
    metrics.agenda_after_s4_total = list_agenda(root).size();
    std::cout << "PASS M8.3A & M8.4 pemulihan A, pemenuhan lokal, drive global, kelangsungan B (refs="
              << refs_in_completed_a << ")\n";

    // =========================================================================
    // SKENARIO 5: Sesi panjang + pemantauan diam (RAM, latensi, agenda, NPU saat diam).
    // =========================================================================
    {
        Conversation conv(root.string());
        std::atomic<int64_t> s5_idle_ms{0};
        ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            if (live) {
                auto r = backend.run_live(req);
                metrics.thinking_step_ms.push_back(r.total_ms);
                return r.text;
            }
            ++backend.generate_calls;
            if (backend.counting_idle.load()) ++backend.idle_calls;
            return R"(<tool_call>{"name":"report_result","arguments":{"text":"Ringkasan siap."}}</tool_call>)";
        }, {{}, {}, [&] { return s5_idle_ms.load(); }});

        const std::vector<std::string> turns = live ? std::vector<std::string>{
            "halo",
            "Berapa 2+2? Jawab singkat.",
            "Sebutkan satu tips merawat anggrek.",
            "halo",
            "Berapa 3+5? Jawab singkat.",
            "bandingkan dua usulan ini dan pilih satu",
            "halo",
            "Apa warna daun yang sehat? Jawab singkat."
        } : std::vector<std::string>{
            "halo",
            "Berapa 2+2?",
            "Sebutkan satu tips merawat anggrek.",
            "halo",
            "bandingkan dua usulan ini dan pilih satu",
            "Berapa 3+5?",
            "halo",
            "Apa yang sudah saya catat tentang anggrek?",
            "Berapa 7+8?",
            "halo"
        };

        for (size_t idx = 0; idx < turns.size(); ++idx) {
            const auto& q = turns[idx];
            auto turn = conv.begin(q, 4096);
            std::string reply;
            try {
                reply = loop.respond(turn, [&](const auto& req) { return speaker_reply_for(q, req); });
            } catch (const std::exception& e) {
                conv.acknowledge(turn.event, "", false);
                throw std::runtime_error("S5 giliran #" + std::to_string(idx + 1) + " (" + q + "): " +
                                         e.what() + " | raw=" + last_speaker_raw);
            }
            assert_no_leak(turn, reply, secret_focus);
            conv.acknowledge(turn.event, reply, true);
            ++metrics.long_turns;
            if (live)
                std::cout << "  S5 turn #" << (idx + 1) << "/" << turns.size() << " OK" << std::endl;
        }

        // Jendela diam melampaui 60 detik: pastikan worker masuk mode istirahat
        // tanpa pemanggilan model/NPU berulang saat tidak ada bukti baru.
        if (refs_in_completed_a == 1) s5_idle_ms.store(120000);
        backend.idle_calls.store(0);
        backend.counting_idle.store(true);
        const auto idle_start = Clock::now();
        const double cpu_before = cpu_time_ms();
        std::this_thread::sleep_for(live ? 5000ms : 250ms);
        metrics.idle_window_ms = std::chrono::duration<double, std::milli>(Clock::now() - idle_start).count();
        metrics.idle_cpu_ms = cpu_time_ms() - cpu_before;
        metrics.npu_governor = read_sysfs("/sys/class/devfreq/fdab0000.npu/governor");
        metrics.npu_cur_freq = read_sysfs("/sys/class/devfreq/fdab0000.npu/cur_freq");
        metrics.npu_load = read_sysfs("/sys/class/devfreq/fdab0000.npu/load");
        backend.counting_idle.store(false);
        metrics.idle_generate_calls = backend.idle_calls.load();
        check(metrics.idle_generate_calls == 0, "S5: terjadi inferensi NPU/model saat diam");
    }

    // Kumpulkan metrik akhir.
    metrics.rss_after_long_mib = peak_rss_mib();
    {
        auto all = list_agenda(root);
        metrics.agenda_after_long_total = all.size();
        for (const auto& it : all) {
            if (!v::is_closed_status(it.status)) ++metrics.agenda_after_long_open;
            if (it.session_id == "lam-thinking") ++metrics.agenda_thinking_rows;
            if (it.session_id == consilium::detail::AssistancePolicy::session) ++metrics.agenda_assist_rows;
        }
        check(metrics.agenda_after_long_open == 0, "S5: masih ada agenda terbuka tersisa setelah sesi selesai");
        metrics.agenda_db_bytes = fs::file_size(root / "voluntas/agenda.sqlite");
        auto reg = read_objects(root);
        metrics.registry_rows = reg.rows.size();
        metrics.registry_json_bytes = Json(reg).dump().size();
    }

    backend.shutdown();

    Json report = {
        {"mode", live ? "rk3588_live" : "deterministic"},
        {"model", live ? "Qwen3-4B-W4A8-Mixed-QQQ-Rot-RK3588.rkopen" : "controlled_generator"},
        {"seed", 42},
        {"cold_load_ms", metrics.cold_load_ms},
        {"speaker_warm_first_median_ms", median(metrics.speaker_warm_first_ms)},
        {"speaker_warm_total_median_ms", median(metrics.speaker_warm_total_ms)},
        {"speaker_warm_samples", metrics.speaker_warm_first_ms.size()},
        {"speaker_recovery_first_ms", metrics.speaker_recovery_first_ms},
        {"speaker_recovery_total_ms", metrics.speaker_recovery_total_ms},
        {"thinking_abort_return_ms", metrics.thinking_abort_return_ms},
        {"thinking_step_median_ms", median(metrics.thinking_step_ms)},
        {"rss_after_setup_mib", metrics.rss_after_setup_mib},
        {"rss_after_scenarios_mib", metrics.rss_after_scenarios_mib},
        {"rss_after_long_mib", metrics.rss_after_long_mib},
        {"idle_window_ms", metrics.idle_window_ms},
        {"idle_generate_calls", metrics.idle_generate_calls},
        {"idle_cpu_ms", metrics.idle_cpu_ms},
        {"npu_governor", metrics.npu_governor},
        {"npu_cur_freq", metrics.npu_cur_freq},
        {"npu_load", metrics.npu_load},
        {"agenda_after_s4_total", metrics.agenda_after_s4_total},
        {"agenda_after_long_total", metrics.agenda_after_long_total},
        {"agenda_after_long_open", metrics.agenda_after_long_open},
        {"agenda_thinking_rows", metrics.agenda_thinking_rows},
        {"agenda_assist_rows", metrics.agenda_assist_rows},
        {"agenda_db_bytes", metrics.agenda_db_bytes},
        {"registry_rows", metrics.registry_rows},
        {"registry_json_bytes", metrics.registry_json_bytes},
        {"long_turns", metrics.long_turns},
        {"refs_in_completed_a", refs_in_completed_a}
    };
    std::cout << "M8_METRICS " << report.dump() << "\n";
    std::cout << "PASS M8 (" << (live ? "RK3588 live" : "deterministic") << ")\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr << e.what() << "\n";
    return 1;
}
