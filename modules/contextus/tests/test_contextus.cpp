#include "contextus/contextus.hpp"

#include <iostream>
#include <stdexcept>

using namespace simulacrum::contextus;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

int main() {
    try {
        Contextus context;
        context.upsert({"a", "history", "first", 4, 1, {}});
        context.upsert({"b", "history", "second", 3, 2, 10});
        context.upsert({"c", "memory", "fact", 2, 9, {}});
        Profile profile{"chat", 5, {{"history", 1}, {"memory", 2}}};
        SourceRule intent{"intent_recognizer/consilium", 1,
                          IntentBinding{"chat", "chat_intent"}};
        Profile active{"active", 6, {profile.sources[0], intent, profile.sources[1]}, "data/lam/memory"};
        IntentProvider provider = [](const IntentSector& sector) {
            require(sector.db_path == "data/lam/memory/shards/intent.sqlite" && sector.pack_id == "chat" &&
                    sector.template_id == "chat_intent", "sector routing");
            return std::vector<Entry>{{"i", "", "greet", 1, 2, {}},
                                      {"j", "", "other", 1, 1, {}}};
        };
        auto output = context.assemble(active, 9, provider);
        require(output.entries.size() == 3 && output.entries[1].source == intent.source &&
                output.entries[1].content == "greet" && output.tokens == 6 &&
                context.snapshot().size() == 3, "transient intent placement");
        active.sources.back().use_memoria = true;
        MemoriaProvider recall = [](const std::string& dir) {
            require(dir == "data/lam/memory", "Memoria storage routing");
            return std::vector<Entry>{{"m", "", "recalled", 2, 1, {}}};
        };
        output = context.assemble(active, 9, provider, recall);
        require(output.entries.size() == 3 && output.entries.back().id == "m" &&
                output.entries.back().source == "memory" && output.tokens == 6 &&
                context.snapshot().size() == 3, "Memoria and intent placement");
        auto expect_invalid = [&](const MemoriaProvider& fn) {
            try { context.assemble(active, 9, provider, fn); }
            catch (const std::invalid_argument&) { return; }
            throw std::runtime_error("invalid Memoria configuration accepted");
        };
        expect_invalid({});
        active.memoria_storage_dir.clear();
        expect_invalid(recall);
        active.memoria_storage_dir = "data/lam/memory";
        active.sources[1].use_memoria = true;
        expect_invalid(recall);
        active.sources[1].use_memoria = false;
        active.intent_enabled = false;
        output = context.assemble(active, 9, {}, recall);
        require(output.entries.size() == 2 && output.entries.back().id == "m", "intent off");
        active.intent_enabled = true;
        active.memoria_phase = Phase::AfterOutput;
        output = context.assemble(active, 9, provider);
        require(output.entries.size() == 2 && output.entries.back().id == "i", "input intent");
        output = context.assemble_at(Phase::AfterOutput, active, 9, {}, recall);
        require(output.entries.size() == 2 && output.entries.back().id == "m", "output memory");
        active.intent_phase = Phase::AfterOutput;
        active.memoria_phase = Phase::Input;
        output = context.assemble(active, 9, {}, recall);
        require(output.entries.size() == 2 && output.entries.back().id == "m", "input memory");
        output = context.assemble_at(Phase::AfterOutput, active, 9, provider);
        require(output.entries.size() == 2 && output.entries.back().id == "i", "output intent");
        active.intent_phase = active.memoria_phase = Phase::Both;
        for (auto phase : {Phase::Input, Phase::AfterOutput}) {
            active.intent_enabled = active.memoria_enabled = true;
            output = context.assemble_at(phase, active, 9, provider, recall);
            require(output.entries.size() == 3 && output.entries[1].id == "i" &&
                    output.entries[2].id == "m", "both providers in both phases");
            active.memoria_enabled = false;
            output = context.assemble_at(phase, active, 9, provider);
            require(output.entries.size() == 2 && output.entries.back().id == "i", "memory off");
            active.intent_enabled = false;
            output = context.assemble_at(phase, active, 9);
            require(output.entries.size() == 1 && output.entries.front().id == "b", "both off");
            active.memoria_enabled = true;
            output = context.assemble_at(phase, active, 9, {}, recall);
            require(output.entries.size() == 2 && output.entries.back().id == "m", "memory only");
        }
        active.intent_enabled = true;
        bool invalid_phase = false;
        try { context.assemble_at(Phase::Both, active, 9, provider, recall); }
        catch (const std::invalid_argument&) { invalid_phase = true; }
        require(invalid_phase, "Both is only a profile setting");
        active.intent_phase = Phase::Input;
        active.sources = {intent, profile.sources[0]};
        active.token_budget = 1;
        output = context.assemble(active, 9, provider);
        require(output.entries.size() == 1 && output.entries.front().id == "i", "intent first");
        bool missing = false;
        try { context.assemble(active, 9); }
        catch (const std::invalid_argument&) { missing = true; }
        require(missing, "missing intent provider");
        active.memoria_storage_dir.clear();
        missing = false;
        try { context.assemble(active, 9, provider); }
        catch (const std::invalid_argument&) { missing = true; }
        require(missing, "empty sector path");
        auto assembled = context.assemble(profile, 9);
        require(assembled.entries.size() == 2 && assembled.entries[0].id == "b" &&
                assembled.entries[1].id == "c" && assembled.tokens == 5, "selection");
        assembled = context.assemble(profile, 10);
        require(assembled.entries.size() == 1 && assembled.entries[0].id == "a", "expiry and budget");
        require(context.snapshot().size() == 3 && context.prune(10) == 1, "prune");
        context.upsert({"a", "history", "updated", 1, 1, {}});
        assembled = context.assemble(profile, 10);
        require(assembled.entries.size() == 2 && assembled.entries[0].content == "updated", "update");
        require(context.erase("a") && !context.erase("a"), "erase");
        context.upsert({"d", "memory", "tie", 1, 9, {}});
        Profile memory{"memory-only", 1, {{"memory", 2}}};
        assembled = context.assemble(memory, 10);
        require(assembled.entries.size() == 1 && assembled.entries[0].id == "d", "skip oversized");
        memory.token_budget = 3;
        assembled = context.assemble(memory, 10);
        require(assembled.entries[0].id == "c", "deterministic tie");
        bool rejected = false;
        try { context.assemble({"bad", 9, {{"memory", 1}, {"memory", 1}}}, 10); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "duplicate rules");
        rejected = false;
        try { context.upsert({"", "source", "", 0, 0, {}}); }
        catch (const std::invalid_argument&) { rejected = true; }
        require(rejected, "invalid entry");
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
