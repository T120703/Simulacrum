#include "runtime_fixture.hpp"
#include "memoria/runtime/machina_embedding_adapter.hpp"
#include <nlohmann/json.hpp>
#include <cstdlib>

using Json = nlohmann::json;

static std::vector<std::string> intents(const Assembly& assembly) {
    std::vector<std::string> values;
    for (const auto& entry : assembly.entries) {
        require(entry.source=="intent", "intent evidence leaked into memory recall");
        values.push_back(entry.content);
    }
    return values;
}

int main(int argc, char** argv) try {
    require(argc>=2,"model path required");
    auto path = std::getenv("CONTEXTUS_EMBEDDING_CONFIG");
    if (!path) return 77;
    auto embedder = std::make_shared<memoria::MachinaEmbeddingAdapter>();
    require(embedder->initialize(path), "embedding initialization");
    Temp tmp;
    auto config = test_config(tmp);
    const auto schema = tmp.dir / "schema.json";
    auto data = Json::parse(std::ifstream(schema));
    auto supplied = Json::parse(std::ifstream(fs::path(argv[1]).parent_path() / "discretio.schema.json"));
    data["sectors"].update(supplied.at("sectors"));
    data["templates"].update(supplied.at("templates"));
    std::ofstream(schema) << data;
    config.sector_namespaces["contrast"] = "intentio";
    Profile profile{"chat",512,{{"intent",5,IntentBinding{"chat","chat.intent"}},
                                {"memory",2,std::nullopt,true}}};
    profile.memoria_storage_dir = (tmp.dir/"db").string();
    profile.pipeline = {IntentStrategy::Discretio,argv[1],"chat.negative"};
    profile.intent_phase = profile.memoria_phase = Phase::Both;
    Contextus context;
    IntentSession session;
    if (argc>2) {
        profile.memoria_enabled=false;
        Runtime runtime(profile,config,{},embedder);
        std::string line;
        while (std::getline(std::cin,line)) {
            auto row=Json::parse(line);
            if (row.at("reset")) session={};
            auto turn=runtime.run_turn(context,1,row.at("input").get<std::string>(),
                [&](auto&,auto&){return row.at("output").get<std::string>();},session);
            std::cout<<Json::array({intents(turn.input),intents(turn.after_output)})<<std::endl;
        }
        return 0;
    }
    {
        Runtime runtime(profile,config,{},embedder);
        auto turn=runtime.run_turn(context,1,"Untuk proyek Lentera, nomor identifikasinya apa ya?",
            [](auto&,auto&){return "ID proyek Lentera LTR-64.";},session);
        require(intents(turn.input)==std::vector<std::string>{"ask_code"},"input decision");
        require(intents(turn.after_output)==std::vector<std::string>{"give_code"},"output decision");
        require(session.focus=="code","dialogue focus");
    }
    profile.memoria_enabled=false;
    {
        Runtime runtime(profile,config,{},embedder);
        auto turn=runtime.run_turn(context,2,"Siapa yang memimpin tim itu sekarang?",
            [](auto&,auto&){return "Mbak Ayu yang pegang.";},session);
        require(intents(turn.input)==std::vector<std::string>{"ask_lead"},"reopened input");
        require(intents(turn.after_output)==std::vector<std::string>{"give_lead"},"reopened output");
    }
    profile.sources.front().max_entries=1;
    profile.intent_phase=Phase::Input;
    {
        Runtime runtime(profile,config,{},embedder);
        IntentSession separate;
        auto turn=runtime.run_turn(context,3,
            "Jam rapat berubah ke pukul 16.00. Di mana kita bertemu?",
            [](auto&,auto&){return "Lokasinya di ruang Kenanga.";},separate);
        require(turn.input.entries.size()==1 && turn.input_intents.size()==2 &&
                turn.input_intents.front().key=="give_time", "full decisions before entry limit");
        require(turn.output_intents.empty() && turn.after_output.entries.empty(), "input only");
        require(session.focus=="lead", "session isolation");
        const auto before=separate;
        bool failed=false;
        try {
            runtime.run_turn(context,4,"Siapa ketua proyek Melati?",
                [](auto&,auto&)->std::string { throw std::logic_error("generation cancelled"); },
                separate);
        } catch (const std::logic_error& e) {
            failed=std::string(e.what())=="generation cancelled";
        }
        require(failed && before.pending==separate.pending && before.focus==separate.focus,
                "failed turn committed state");
    }
    return 0;
} catch (const std::exception& e) { std::cerr<<e.what()<<std::endl; return 1; }
