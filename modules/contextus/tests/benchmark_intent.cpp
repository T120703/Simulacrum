#include "runtime_fixture.hpp"
#include "machina/machina.hpp"
#include "memoria/runtime/machina_embedding_adapter.hpp"
#include <cstdlib>
#include <cmath>
#include <numeric>

int main(int argc, char** argv) try {
    const std::string mode = argc >= 2 ? argv[1] : "live";
    const bool guided = mode == "guided";
    const bool reverse = mode == "reverse" || guided;
    const bool live = mode == "live" || reverse;
    const bool input_only = mode == "input" || mode == "combo-input";
    const bool output_only = mode == "output" || mode == "combo-output";
    require(argc == 1 || (argc == 2 && (reverse || mode == "embed")) || (argc == 3 && (mode == "baseline" || mode == "contrast" ||
            input_only || output_only)), "usage: benchmark [embed | reverse | guided | (baseline|contrast|input|output|combo-input|combo-output) dataset]");
    const char* embedding = std::getenv("CONTEXTUS_EMBEDDING_CONFIG");
    const char* llm = std::getenv("CONTEXTUS_LLM_MODEL");
    if (!embedding || (live && !llm)) {
        std::cout << "Set CONTEXTUS_EMBEDDING_CONFIG and CONTEXTUS_LLM_MODEL\n";
        return 77;
    }
    Temp tmp;
    auto config = test_config(tmp);
    auto embedder = std::make_shared<memoria::MachinaEmbeddingAdapter>();
    require(embedder->initialize(embedding), "embedding initialization failed");
    const auto vector = embedder->embed("proyek");
    require(!vector.empty(), "empty embedding");
    std::cerr << "Embedding dimension " << vector.size() << std::endl;
    Profile profile{"live", 512, {{"intent", 1, IntentBinding{"chat", "chat.intent"}},
                                  {"memory", 1, std::nullopt, true}}};
    profile.memoria_storage_dir = (tmp.dir / "db").string();
    profile.intent_phase = profile.memoria_phase = Phase::Both;
    std::vector<std::pair<std::string,std::vector<std::string>>> examples = {
        {"ask_code", {"Apa kode proyek Melati?", "Bisa beri tahu ID proyek Cemara?"}},
        {"give_code", {"Kode proyek Melati adalah K7.", "ID untuk Cemara yaitu R19."}},
        {"ask_time", {"Kapan rapat Melati dimulai?", "Jam berapa pertemuan Cemara?"}},
        {"give_time", {"Rapat Melati dimulai pukul 10.00.", "Pertemuan Cemara hari Sabtu."}},
        {"ask_place", {"Di mana lokasi rapat Melati?", "Pertemuan Cemara di ruang apa?"}},
        {"give_place", {"Lokasi rapat Melati di aula.", "Pertemuan Cemara di ruang Ungu."}},
        {"ask_lead", {"Siapa ketua proyek Melati?", "Siapa penanggung jawab Cemara?"}},
        {"give_lead", {"Ketua proyek Melati adalah Nina.", "Cemara dipimpin oleh Bima."}}
    };
    if (mode == "embed") {
        auto encode = [&](const std::string& text) {
            auto v = embedder->embed(text);
            require(v.size() == vector.size(), "inconsistent embedding dimension");
            const double norm = std::sqrt(std::inner_product(v.begin(), v.end(), v.begin(), 0.0));
            require(std::isfinite(norm) && norm > 0, "invalid vector");
            for (auto& x : v) x /= norm;
            return v;
        };
        std::map<std::string, std::vector<std::vector<float>>> references;
        for (const auto& [label, texts] : examples)
            for (const auto& text : texts) references[label].push_back(encode(text));
        std::string line;
        while (std::getline(std::cin, line)) {
            auto row = memoria::Json::parse(line);
            auto v = encode(row.at("text").get<std::string>());
            for (const auto& [label, vectors] : references) {
                double best = -1;
                for (const auto& ref : vectors)
                    best = std::max(best, std::inner_product(v.begin(), v.end(), ref.begin(), 0.0));
                row["scores"][label] = best;
            }
            row["dimension"] = v.size();
            std::cout << row.dump() << std::endl;
        }
        return 0;
    }
    if (mode == "contrast" || mode.rfind("combo-", 0) == 0) {
        examples = {
            {"ask_code", {"Apa kode proyek Melati?", "ID proyek Cemara itu apa?"}},
            {"give_code", {"Kode proyek Melati adalah K7.", "ID proyek Cemara itu R19."}},
            {"ask_time", {"Rapat Melati dimulai pukul berapa?", "Pertemuan Cemara hari apa?"}},
            {"give_time", {"Rapat Melati dimulai pukul 10.00.", "Pertemuan Cemara hari Sabtu."}},
            {"ask_place", {"Lokasi rapat Melati di mana?", "Pertemuan Cemara di ruang apa?"}},
            {"give_place", {"Lokasi rapat Melati di aula.", "Pertemuan Cemara di ruang Ungu."}},
            {"ask_lead", {"Siapa ketua proyek Melati?", "Cemara dipimpin oleh siapa?"}},
            {"give_lead", {"Ketua proyek Melati adalah Nina.", "Cemara dipimpin oleh Bima."}}
        };
    }
    if (input_only) profile.intent_phase = Phase::Input;
    if (output_only) profile.intent_phase = Phase::AfterOutput;
    if (mode == "baseline") profile.sources.front().max_entries = 8;
    std::vector<std::pair<std::string,std::string>> cases = {
        {"code","Apa kode proyek Kenari?"}, {"time","Kapan rapat Anggrek dimulai?"},
        {"place","Di mana rapat Kenari diadakan?"}, {"lead","Siapa pemimpin proyek Anggrek?"},
        {"code","ID Anggrek itu apa ya?"}, {"time","Rapat Kenari jam berapa?"},
        {"place","Ruang mana yang dipakai tim Anggrek untuk rapat?"}, {"lead","Kenari dipimpin siapa?"},
        {"code","Aku lupa nomor identifikasi Kenari."}, {"time","Aku perlu jadwal pertemuan Anggrek."},
        {"place","Aku mau ikut rapat Kenari, harus ke mana?"}, {"lead","Aku perlu nama ketua tim Anggrek."},
        {"code","Tolong cek kode untuk Anggrek."}, {"time","Boleh ingatkan waktu rapat Kenari?"},
        {"place","Tolong sebutkan tempat pertemuan Anggrek."}, {"lead","Boleh tahu siapa yang bertanggung jawab atas Kenari?"},
        {"code","Kenari pakai ID yang mana?"}, {"time","Tim Anggrek berkumpul hari apa?"},
        {"place","Lokasi pertemuan Kenari di sebelah mana?"}, {"lead","Siapa yang mengepalai Anggrek?"},
        {"code","Bisa carikan pengenal proyek Anggrek?"}, {"time","Kapan aku mesti hadir di pertemuan Kenari?"},
        {"place","Anggrek rapatnya di mana sih?"}, {"lead","Untuk proyek Kenari, siapa PIC-nya?"}
    };
    if (reverse) cases = {
        {"code", "Kode proyek Kenari yang baru adalah GARUDA81."},
        {"time", "Rapat Anggrek diundur ke Jumat pukul 15.30."},
        {"place", "Pertemuan Kenari sekarang di ruang Merah."},
        {"lead", "Mulai hari ini Anggrek dipimpin oleh Rani."},
        {"code", "Aku baru dapat ID proyek Anggrek, yaitu NUSA506."},
        {"time", "Tim Kenari akan berkumpul Selasa jam delapan pagi."},
        {"place", "Lokasi rapat Anggrek pindah ke aula utama."},
        {"lead", "Fajar menggantikan Sari sebagai ketua proyek Kenari."}
    };
    {
        memoria::MemoriaStore store;
        config.storage_dir = profile.memoria_storage_dir;
        auto opened = store.open(config, embedder);
        require(opened.ok(), opened.error_message);
        require(!store.is_lexical_only(), "vector search unavailable");
        consilium::runtime::MemoriaIntentRetriever adapter(store, {{"chat","chat.intent"}});
        ci::IntentPackConfig pack;
        pack.pack_id = "chat";
        std::vector<ci::IntentRecord> records;
        for (const auto& [key, texts] : examples) {
            if (input_only && key.rfind("ask_", 0) != 0) continue;
            if (output_only && key.rfind("give_", 0) != 0) continue;
            ci::IntentRecord r;
            r.key = key;
            r.pack_id = "chat";
            r.examples = texts;
            records.push_back(r);
        }
        adapter.upsert_group(pack, records);
        for (const std::string text : {
                "Proyek Kenari berkode ZEBRA742 dan dipimpin oleh Sari. Rapat Kenari hari Senin pukul 09.00 di ruang Biru.",
                "Proyek Anggrek berkode DELTA903 dan dipimpin oleh Deni. Rapat Anggrek hari Kamis pukul 14.00 di ruang Hijau."}) {
            auto added = store.add("fact", memoria::Json{{"llm_content", {{"text", text}}}});
            require(added.ok(), added.error_message);
        }
        require(store.flush().ok(), "flush failed");
    }
    Runtime runtime(profile, config, {}, embedder);
    auto prediction = [](const Assembly& assembly) -> std::string {
        for (const auto& e : assembly.entries) if (e.source == "intent") return e.content;
        return "none";
    };
    if (!live) {
        auto biased = [](const Assembly& assembly, const std::string& prefix) {
            const Entry* best = nullptr;
            int score = 0;
            for (const auto& e : assembly.entries) {
                if (e.source != "intent") continue;
                // Runtime stores the accepted score in millionths. Preserve ties.
                const int adjusted = e.priority + (e.content.rfind(prefix, 0) == 0 ? 50000 : 0);
                if (!best || adjusted > score) {
                    best = &e;
                    score = adjusted;
                }
            }
            return best ? best->content : std::string("none");
        };
        std::ifstream file(argv[2]);
        auto data = memoria::Json::parse(file);
        require(data.is_array() && !data.empty(), "missing replay rows");
        for (const auto& row : data) {
            auto turn = runtime.run_turn(Contextus{}, 1, row.at("input").get<std::string>(),
                [&](const std::string&, const Assembly&) { return row.at("output").get<std::string>(); });
            memoria::Json result{{"case", row.at("case")}, {"input", prediction(turn.input)},
                                 {"output", prediction(turn.after_output)}};
            if (mode == "baseline") {
                result["soft_input"] = biased(turn.input, "ask_");
                result["soft_output"] = biased(turn.after_output, "give_");
                for (const auto& e : turn.input.entries)
                    if (e.source == "intent") result["input_scores"][e.content] = e.priority;
                for (const auto& e : turn.after_output.entries)
                    if (e.source == "intent") result["output_scores"][e.content] = e.priority;
            }
            std::cout << result.dump() << std::endl;
        }
        return 0;
    }
    machina::Machina engine;
    machina::MachinaConfig env;
    env.session_cache_path = (tmp.dir / "sessions").string();
    engine.configure(machina::ConfigSource<machina::MachinaConfig>(env));
    machina::ModelConfig model;
    model.modality = machina::Modality::Llm;
    model.backend = "llama_cpp";
    model.path = llm;
    model.context_length = 512;
    model.threads = 2;
    machina::LlmParams params;
    params.thinking_mode = "disabled";
    params.sampler.mode = "greedy";
    model.llm = params;
    const std::vector<std::string> followups = {"waktu rapat", "tempat rapat", "ketua proyek",
        "kode proyek", "tempat rapat", "ketua proyek", "kode proyek", "waktu rapat"};
    size_t index = 0;
    auto generate = [&](const std::string& input, const Assembly& assembly) {
        machina::ChatMessage msg;
        msg.role = "user";
        for (const auto& e : assembly.entries)
            if (e.source == "memory") msg.content += "Catatan: " + e.content + "\n";
        msg.content += input;
        machina::ChatInput chat;
        if (reverse) {
            machina::ChatMessage system;
            system.role = "system";
            system.content = "Anda asisten proyek. Pengguna memberi pembaruan. Tanyakan kembali kepada pengguna tentang "
                             + followups.at(index) + " terbaru dalam bahasa Indonesia.";
            if (guided) {
                system.content = "Anda sedang mewawancarai pengguna. Tanyakan detail yang belum diketahui.";
                chat.messages.push_back(system);
                machina::ChatMessage example, reply;
                example.role = "user";
                example.content = "Rapat proyek Mawar besok. [Cari tahu: lokasi rapat]";
                reply.role = "assistant";
                reply.content = "Di mana rapat proyek Mawar akan diadakan?";
                chat.messages.push_back(example);
                chat.messages.push_back(reply);
                msg.content = input + " [Cari tahu: " + followups.at(index) + "]";
            } else {
                chat.messages.push_back(system);
            }
        }
        chat.messages.push_back(msg);
        machina::GenerateRequest req;
        req.input = chat;
        req.options.max_tokens = 256;
        req.options.strip_thinking = true;
        auto result = engine.generate(machina::ConfigSource<machina::ModelConfig>(model), req);
        require(result.ok() && result.value.as_text(), "LLM failed " + result.error_message);
        return result.value.as_text()->text;
    };
    for (const auto& [topic, input] : cases) {
        auto turn = runtime.run_turn(Contextus{}, 1, input, generate);
        memoria::Json row{{"input", input}, {"expected", (reverse ? "give_" : "ask_") + topic},
                          {"input_prediction", prediction(turn.input)}, {"output", turn.output},
                          {"output_prediction", prediction(turn.after_output)}};
        for (const auto& e : turn.input.entries)
            if (!guided && e.source == "memory") row["memory"] = e.content;
        if (reverse) {
            row["case"] = (guided ? 33 : 25) + index;
            row["guided"] = guided;
            row["followup"] = followups.at(index++);
        }
        std::cout << row.dump() << std::endl;
    }
} catch (const std::exception& e) {
    std::cerr << e.what() << '\n';
    return 1;
}
