#include "note_store.hpp"
#include "thinking.hpp"
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace {
namespace agent = simulacrum::agent;
namespace machina = simulacrum::machina;
using Json = nlohmann::json;

void check(bool ok, const std::string& msg) {
    if (!ok) throw std::runtime_error(msg);
}

struct EnvGuard {
    std::string key;
    bool had = false;
    std::string prev;
    EnvGuard(std::string k, const std::string& val) : key(std::move(k)) {
        if (const char* p = std::getenv(key.c_str())) { had = true; prev = p; }
        setenv(key.c_str(), val.c_str(), 1);
    }
    ~EnvGuard() {
        if (had) setenv(key.c_str(), prev.c_str(), 1);
        else unsetenv(key.c_str());
    }
};
} // namespace

int main() {
    const auto dir = std::filesystem::temp_directory_path() / "simulacrum-agent-note-store-test";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    // 1. Standalone NoteStore CRUD, FTS5 search, detailed focused/paginated read, durability
    {
        const std::string db_path = (dir / "standalone_notes.sqlite").string();
        std::string long_body =
            "Dokumen Arsitektur Proyek Helios-9.\n"
            "Bagian 1: Daya subsistem terdiri dari Sensor-A (12W), Pompa-B (28W), dan Radio-C (8W). "
            "Batas baterai harian adalah 45W.\n"
            "Bagian 2: Jika total daya melebihi 45W, Pompa-B wajib diturunkan ke mode hemat (20W).\n"
            "Bagian 3: Prosedur darurat lapangan mengharuskan operator memeriksa katup utama, "
            "mematikan pompa sekunder, menunggu 15 menit hingga alarm kuning padam, dan memasukkan "
            "token pemutus darurat XRAY-9921-OMEGA pada panel kontrol utama.";
        {
            agent::NoteStore store(db_path);
            auto rec = store.create("Spesifikasi Helios-9", long_body, {"proyek", "helios-9"},
                                    {"https://example.com/helios-9"}, 1000);
            check(rec.note_id == "N-000001", "expected first note_id N-000001, got " + rec.note_id);
            check(store.count() == 1, "expected 1 note");

            auto hits = store.search("token pemutus darurat Helios-9", "", 5, 160);
            check(hits.size() == 1 && hits[0].note_id == "N-000001", "FTS5 note search failed");
            check(hits[0].truncated, "expected long note search snippet to be flagged truncated");

            auto focused = store.read_detail("N-000001", "Apa token pemutus darurat?", 0, 200);
            check(focused && focused->content.find("XRAY-9921-OMEGA") != std::string::npos,
                  "focused note_read missed XRAY-9921-OMEGA");

            auto full = store.read_detail("N-000001", "", 0, 2400);
            check(full && !full->has_more && full->content == long_body,
                  "full note_read should preserve entire detailed content verbatim");

            auto updated = store.update("N-000001", "\\n\\nRevisi 2: Kode otorisasi HELIOS-SAFE-774.\\nStatus: aktif.", "append",
                                        std::nullopt, std::nullopt,
                                        std::vector<std::string>{"https://example.com/rev2"}, 2000);
            check(updated && updated->content.find("HELIOS-SAFE-774") != std::string::npos &&
                  updated->content.find("\\n") == std::string::npos &&
                  updated->content.find("HELIOS-SAFE-774.\nStatus: aktif.") != std::string::npos &&
                  updated->source_refs.size() == 2,
                  "note_update append/newline normalization failed");
        }
        // Reopen to verify SQLite durability
        {
            agent::NoteStore reopened(db_path);
            check(reopened.count() == 1, "reopened NoteStore lost note");
            auto rec = reopened.get("N-000001");
            check(rec && rec->content.find("HELIOS-SAFE-774") != std::string::npos,
                  "reopened NoteStore lost appended content");
            check(reopened.remove("N-000001") && reopened.count() == 0, "note_delete failed");
        }
    }

    // 2. Strict separation in Conversation + Reactive `notes` Worker via Orchestrator
    {
        EnvGuard env_mem("SIMULACRUM_MEMORY_CONFIG", "");
        const auto conv_dir = dir / "conv";
        agent::Conversation conv(conv_dir.string());
        conv.set_context_length(32768); // standard profile

        int orch_step = 0;
        int worker_step = 0;
        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            const auto& payload = chat.messages.back().content;
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                ++orch_step;
                if (orch_step == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","brief":"Cari dan baca isi detail catatan Proyek Helios-9 lalu tambahkan kode otorisasi HELIOS-SAFE-774"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Catatan N-000001 memuat token darurat XRAY-9921-OMEGA dan telah diperbarui dengan HELIOS-SAFE-774.","evidence_ids":["N-000001"],"grounding_status":"grounded"}}</tool_call>)";
            }
            ++worker_step;
            const auto parsed = Json::parse(payload);
            if (worker_step == 1) {
                return R"(<tool_call>{"name":"note_search","arguments":{"query":"Helios-9"}}</tool_call>)";
            }
            if (worker_step == 2) {
                const auto& hits = parsed.at("collected").back().at("hits");
                check(!hits.empty() && hits.front().at("note_id") == "N-000001", "note_search did not return N-000001");
                return R"(<tool_call>{"name":"note_read","arguments":{"note_id":"N-000001"}}</tool_call>)";
            }
            if (worker_step == 3) {
                const auto& rd = parsed.at("collected").back();
                check(rd.at("found").get<bool>() &&
                      rd.at("content").get<std::string>().find("XRAY-9921-OMEGA") != std::string::npos,
                      "note_read did not return full detail");
                return R"(<tool_call>{"name":"note_update","arguments":{"note_id":"N-000001","mode":"append","content":"Kode otorisasi: HELIOS-SAFE-774"}}</tool_call>)";
            }
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Catatan N-000001 dibaca dan diperbarui","evidence_ids":["N-000001"]}}</tool_call>)";
        });

        // 2A. `Catat:` saves ONLY into NoteStore, NOT MemoriaStore!
        auto save_turn = conv.begin(
            "Catat: Dokumen teknis Proyek Helios-9 memiliki prosedur darurat lapangan dengan token XRAY-9921-OMEGA.",
            4096);
        auto save_reply = loop.respond(save_turn, [](const machina::GenerateRequest&) {
            return R"({"type":"public","text":"Baik, sudah saya simpan ke catatan."})";
        });
        conv.acknowledge(save_turn.event, save_reply, true);
        check(conv.notes().count() == 1, "Catat: must save into NoteStore");
        check(conv.cognitive_snapshot().facts == 0, "Catat: must NOT pollute MemoriaStore facts in M10+ mode");
        check(conv.cognitive_snapshot().notes == 1, "cognitive_snapshot.notes must be 1");

        // 2B. Proactive Speaker fast-path has 0% note injection!
        // Querying Helios-9 without proactive memory must start as memory_miss (`chat.tidak_tahu`),
        // and only retrieve the note REACTIVELY through Orchestrator -> `notes` Worker!
        auto ask_turn = conv.begin("Buka catatan Proyek Helios-9 dan tambahkan kode HELIOS-SAFE-774.", 4096);
        check(ask_turn.evidence_ids.empty(), "NoteStore must NOT be proactively injected into Speaker evidence_ids");
        auto ask_reply = loop.respond(ask_turn, [&](const machina::GenerateRequest& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.messages.front().content.find("XRAY-9921-OMEGA") != std::string::npos,
                  "Speaker did not receive reactive Orchestrator report (orch_step=" + std::to_string(orch_step) +
                  ", worker_step=" + std::to_string(worker_step) + ", route=" + loop.snapshot().last_route +
                  ", sys=" + chat.messages.front().content.substr(0, 200) + ")");
            return R"({"type":"public","text":"Catatan N-000001 berisi token XRAY-9921-OMEGA dan sudah diperbarui."})";
        });
        check(loop.snapshot().last_route == "orchestrator-notes",
              "expected orchestrator-notes route, got " + loop.snapshot().last_route);
        check(ask_reply.find("XRAY-9921-OMEGA") != std::string::npos, "expected reactive note answer");
        conv.acknowledge(ask_turn.event, ask_reply, true);

        // Verify note_update persisted in NoteStore
        auto after = conv.notes().get("N-000001");
        check(after && after->content.find("HELIOS-SAFE-774") != std::string::npos,
              "notes Worker note_update did not persist");
    }

    // 3. Line numbering (L1..Lx), line-range read_detail, and Speaker pass-by-reference alias expansion
    {
        EnvGuard env_mem("SIMULACRUM_MEMORY_CONFIG", "");
        const auto conv_dir = dir / "alias_test";
        agent::Conversation conv(conv_dir.string());
        conv.set_context_length(4096); // compact profile (Speaker max_tokens=256)

        std::string long_doc;
        for (int ln = 1; ln <= 20; ++ln) {
            if (!long_doc.empty()) long_doc.push_back('\n');
            long_doc += "Baris ke-" + std::to_string(ln) +
                        ": Spesifikasi detail subsistem Helios-9 modul #" + std::to_string(ln) +
                        " dengan kode kalibrasi CAL-90" + std::to_string(ln) + " dan catatan panjang operasional.";
        }
        check(long_doc.size() > 1800, "test doc should exceed compact Speaker context/max_tokens");
        auto created = conv.notes().create("Dokumen Panjang Helios-9", long_doc, {"helios-9"}, {}, 3000);
        check(created.note_id == "N-000001", "expected N-000001");

        // 3A. Numbered line-range reading
        auto slice = conv.notes().read_detail("N-000001", "", 0, 2400, 3, 5);
        check(slice && slice->start_line == 3 && slice->end_line == 5 && slice->total_lines == 20,
              "line range metadata mismatch");
        check(slice->alias == "[[N-000001:L3-L5]]", "unexpected slice alias: " + slice->alias);
        check(slice->numbered_content.find("L3: Baris ke-3:") != std::string::npos &&
              slice->numbered_content.find("L5: Baris ke-5:") != std::string::npos &&
              slice->numbered_content.find("L6:") == std::string::npos,
              "numbered_content L3..L5 mismatch");

        // 3B. Direct expand_aliases unit checks
        const auto exp_single = conv.notes().expand_aliases("Cek: [[N-000001:L7]]");
        check(exp_single.find("Baris ke-7:") != std::string::npos && exp_single.find("CAL-907") != std::string::npos,
              "single-line alias expansion failed");
        const auto exp_range = conv.notes().expand_aliases("Rentang:\n[[N-000001:L2-L4]]");
        check(exp_range.find("Baris ke-2:") != std::string::npos &&
              exp_range.find("Baris ke-4:") != std::string::npos &&
              exp_range.find("Baris ke-5:") == std::string::npos,
              "range alias expansion failed");
        const auto exp_unknown = conv.notes().expand_aliases("Tetap: [[N-999999:L1-L2]]");
        check(exp_unknown == "Tetap: [[N-999999:L1-L2]]", "unknown note alias must remain safely untouched");

        // 3C. End-to-end compact Speaker emits ONLY compact alias `[[N-000001:L1-L20]]` (~30 tokens),
        // and runtime automatically expands it to the full >1800-char verbatim note!
        int orch_step = 0;
        int worker_step = 0;
        agent::ThinkingLoop loop(conv, 4096, [&](const machina::GenerateRequest& req) -> std::string {
            if (req.session_id == agent::Orchestrator::kOrchestratorSession) {
                ++orch_step;
                if (orch_step == 1) {
                    return R"(<tool_call>{"name":"dispatch_worker","arguments":{"worker_type":"notes","brief":"Baca alias catatan Dokumen Panjang Helios-9"}}</tool_call>)";
                }
                return R"(<tool_call>{"name":"report_to_speaker","arguments":{"conclusion":"Berikut isi lengkap Dokumen Panjang Helios-9: [[N-000001:L1-L20]]","evidence_ids":["N-000001"],"grounding_status":"grounded"}}</tool_call>)";
            }
            ++worker_step;
            if (worker_step == 1) {
                return R"(<tool_call>{"name":"note_read","arguments":{"note_id":"N-000001","start_line":1,"end_line":5}}</tool_call>)";
            }
            return R"(<tool_call>{"name":"finish_worker","arguments":{"status":"ok","summary":"Catatan panjang 20 baris siap direferensikan via [[N-000001:L1-L20]]","evidence_ids":["N-000001"]}}</tool_call>)";
        });

        auto show_turn = conv.begin("Buka catatan Dokumen Panjang Helios-9 dan tampilkan seluruh isinya.", 4096);
        auto expanded_reply = loop.respond(show_turn, [](const machina::GenerateRequest& req) {
            const auto& chat = std::get<machina::ChatInput>(req.input);
            check(chat.messages.front().content.find("[[N-000001:L1-L20]]") != std::string::npos,
                  "Speaker did not receive compact alias in OrchestratorReport");
            // Speaker only outputs the tiny alias!
            return R"({"type":"public","text":"Berikut isi lengkap Dokumen Panjang Helios-9:\n[[N-000001:L1-L20]]"})";
        });
        check(expanded_reply.size() > 1800, "Speaker alias was not expanded to full >1800-char note");
        check(expanded_reply.find("Baris ke-1:") != std::string::npos &&
              expanded_reply.find("Baris ke-20:") != std::string::npos &&
              expanded_reply.find("CAL-9020") != std::string::npos &&
              expanded_reply.find("[[N-000001") == std::string::npos,
              "Speaker alias expansion incomplete");
        conv.acknowledge(show_turn.event, expanded_reply, true);
    }

    std::filesystem::remove_all(dir);
    std::cout << "agent-note-store-tests passed\n";
    return 0;
}
