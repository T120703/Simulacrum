// Unit test Tahap 2: ActionExecutor (eksekusi fungsi & program) + pagar konfirmasi.
#include "intent-injector/action_executor.hpp"
#include "intent-injector/instruction_injector.hpp"

#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

using namespace simulacrum::intent;

namespace {

void require(bool cond, const std::string& msg) {
    if (!cond) throw std::runtime_error("TEST GAGAL: " + msg);
}

void test_function_auto_and_alias_injection_bridge() {
    auto shared_aliases = std::make_shared<VariableAliasRegistry>();
    shared_aliases->register_state_alias("target_file", "code.file", "unknown.cpp");
    shared_aliases->register_state_alias("lint_summary", "tool.lint.output", "(belum ada)");
    shared_aliases->register_alias(
        "debug_context_block",
        "=== HASIL ANALISIS ===\nFile: {target_file}\nTemuan: {lint_summary}\nStatus: {state.lint.severity|normal}"
    );

    ActionExecutor exec;
    exec.set_aliases(shared_aliases);

    int call_count = 0;
    exec.register_function("run_lint", [&](const FunctionCallContext& ctx) {
        ++call_count;
        FunctionCallOutput out;
        out.output = "0 error pada " + (ctx.args.empty() ? "?" : ctx.args[0]);
        out.state_updates["lint.severity"] = "clean";
        return out;
    });

    ActionDefinition def;
    def.name             = "lint_check";
    def.kind             = ActionKind::Function;
    def.target           = "run_lint";
    def.args             = {"{target_file}"};
    def.policy           = ExecutionPolicy::Auto;
    def.output_state_key = "tool.lint.output";
    def.condition        = [](const SystemState& s) { return s.get_string("mode") == "debug"; };
    exec.register_action(def);

    SystemState s;
    s.set("mode", "debug");
    s.set("code.file", "main.cpp");

    auto batch = exec.execute(s);
    require(call_count == 1, "fungsi harus terpanggil otomatis");
    require(batch.results.size() == 1 && batch.results[0].ok(), "status success");
    require(!batch.has_pending(), "tidak ada pending untuk policy Auto");
    require(batch.state.get_string("tool.lint.output") == "0 error pada main.cpp", "output masuk ke state");
    require(batch.state.get_string("lint.severity") == "clean", "state_updates masuk ke state");

    // Hubungkan langsung ke InstructionInjector Tahap 1
    InjectionConfig icfg;
    icfg.max_instruction_chars = 0;
    InstructionInjector inj(icfg);
    inj.set_aliases(shared_aliases);
    inj.register_template_rule(
        "inject_lint",
        [](const SystemState& st) { return st.has("tool.lint.output"); },
        "{debug_context_block}",
        100, "prefix", "[TOOL]", ""
    );

    auto injected = inj.inject("Periksa kode saya", batch.state);
    require(injected.find("File: main.cpp") != std::string::npos, "alias target_file ter-inject");
    require(injected.find("Temuan: 0 error pada main.cpp") != std::string::npos, "hasil fungsi ter-inject via alias");
    require(injected.find("Status: clean") != std::string::npos, "state_updates ter-inject");
}

void test_two_phase_confirmation_guard() {
    ActionExecutor exec;
    int executed = 0;
    exec.register_function("delete_cache", [&](const FunctionCallContext& ctx) {
        ++executed;
        FunctionCallOutput out;
        out.output = "cache dihapus: " + (ctx.args.empty() ? "" : ctx.args[0]);
        return out;
    });

    ActionDefinition def;
    def.name             = "clear_cache";
    def.kind             = ActionKind::Function;
    def.target           = "delete_cache";
    def.args             = {"{state.cache_dir|/tmp/cache}"};
    def.policy           = ExecutionPolicy::RequireConfirmation;
    def.output_state_key = "cache.result";
    def.description      = "Hapus cache sementara";
    def.condition        = [](const SystemState& s) { return s.get_bool("want_clear"); };
    exec.register_action(def);

    SystemState s;
    s.set("want_clear", true);
    s.set("cache_dir", "/tmp/sim_cache");

    // Fase 1: execute() menahan aksi
    auto batch = exec.execute(s);
    require(executed == 0, "aksi RequireConfirmation TIDAK boleh langsung berjalan");
    require(batch.has_pending() && batch.pending.size() == 1, "1 aksi masuk antrean pending");
    require(batch.results[0].is_pending(), "ActionResult berstatus PendingConfirmation");
    require(batch.pending[0].resolved_args.size() == 1 &&
            batch.pending[0].resolved_args[0] == "/tmp/sim_cache",
            "argumen sudah di-resolve saat preview konfirmasi");

    const std::string req_id = batch.pending[0].request_id;
    require(exec.has_pending(req_id), "request_id tersimpan di executor");

    // Fase 2A: konfirmasi -> baru berjalan dan memperbarui state
    auto confirmed = exec.confirm(req_id, &batch.state);
    require(executed == 1, "aksi berjalan setelah confirm()");
    require(confirmed.ok(), "hasil confirm ok");
    require(batch.state.get_string("cache.result") == "cache dihapus: /tmp/sim_cache",
            "output ditulis ke state setelah confirm");
    require(exec.pending_count() == 0, "antrean pending kosong setelah confirm");

    // Fase 2B: reject -> dibatalkan, fungsi tidak berjalan
    auto batch2 = exec.execute(s);
    require(batch2.has_pending(), "pending kedua terbentuk");
    auto rejected = exec.reject(batch2.pending[0].request_id, "user menolak");
    require(rejected.status == ActionStatus::Rejected, "status Rejected");
    require(executed == 1, "fungsi tetap tidak berjalan saat reject");
    require(exec.pending_count() == 0, "antrean pending kosong setelah reject");
}

void test_inline_confirmation_handler_and_deny_policy() {
    ActionExecutor exec;
    int runs = 0;
    exec.register_function("ping", [&](const FunctionCallContext&) {
        ++runs;
        return FunctionCallOutput{true, 0, "pong", "", {}};
    });

    auto make_action = [](const std::string& name, ExecutionPolicy pol) {
        ActionDefinition d;
        d.name = name;
        d.kind = ActionKind::Function;
        d.target = "ping";
        d.policy = pol;
        d.condition = [](const SystemState&) { return true; };
        return d;
    };

    exec.register_action(make_action("act_approve", ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("act_reject",  ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("act_defer",   ExecutionPolicy::RequireConfirmation));
    exec.register_action(make_action("act_deny",    ExecutionPolicy::Deny));

    bool handler_called_for_deny = false;
    exec.set_confirmation_handler([&](const PendingAction& req) {
        if (req.action_name == "act_deny") handler_called_for_deny = true;
        if (req.action_name == "act_approve") return ConfirmationDecision::Approve;
        if (req.action_name == "act_reject")  return ConfirmationDecision::Reject;
        return ConfirmationDecision::Defer;
    });

    auto batch = exec.execute(SystemState{});
    require(!handler_called_for_deny, "policy Deny tidak boleh memanggil confirmation handler");
    require(runs == 1, "hanya act_approve yang langsung berjalan");
    require(batch.pending.size() == 1 && batch.pending[0].action_name == "act_defer",
            "hanya act_defer yang masuk pending");

    auto status_of = [&](const std::string& name) {
        for (const auto& r : batch.results) if (r.action_name == name) return r.status;
        return ActionStatus::NotFound;
    };
    require(status_of("act_approve") == ActionStatus::Success, "act_approve success");
    require(status_of("act_reject")  == ActionStatus::Rejected, "act_reject rejected");
    require(status_of("act_defer")   == ActionStatus::PendingConfirmation, "act_defer pending");
    require(status_of("act_deny")    == ActionStatus::Denied, "act_deny denied");
}

void test_intent_result_trigger_bridge() {
    ActionExecutor exec;
    exec.register_function("fetch_rag", [](const FunctionCallContext& ctx) {
        return FunctionCallOutput{true, 0, "docs_for_" + ctx.state.get_string("rag.role_filter"), "", {}};
    });

    ActionDefinition def;
    def.name = "rag_lookup";
    def.kind = ActionKind::Function;
    def.target = "fetch_rag";
    def.policy = ExecutionPolicy::Auto;
    def.output_state_key = "rag.docs";
    def.trigger.conditions = {
        TriggerCondition{"domain.rag", StateOp::Active, "", ConditionSource::Intent, 0.5f}
    };
    exec.register_action(def);

    IntentResult ir;
    IntentMatch m;
    m.key = "domain.rag";
    m.score = 0.82f;
    m.accepted = true;
    ir.matches.push_back(m);
    ir.state.set("rag.role_filter", "user");

    auto batch = exec.execute(ir);
    require(batch.results.size() == 1 && batch.results[0].ok(), "aksi terpicu dari IntentResult");
    require(batch.state.get_string("rag.docs") == "docs_for_user", "output rag masuk state");
}

#ifndef _WIN32
void test_external_program_guard_no_shell_injection_and_timeout() {
    // 1. Default: allow_external_programs == false -> diblokir
    {
        ActionExecutor exec;
        ActionDefinition prog;
        prog.name = "echo_test";
        prog.kind = ActionKind::Program;
        prog.target = "echo";
        prog.args = {"halo"};
        prog.policy = ExecutionPolicy::Auto;
        exec.register_action(prog);

        SystemState s;
        auto r = exec.run_action("echo_test", s);
        require(r.status == ActionStatus::Blocked, "program eksternal diblokir saat allow_external_programs=false");
    }

    // 2. Allowlist + default RequireConfirmation + anti shell-injection
    {
        ExecutorConfig cfg;
        cfg.allow_external_programs = true;
        cfg.allowed_programs = {"echo", "sleep"};
        cfg.default_program_policy = ExecutionPolicy::RequireConfirmation;
        ActionExecutor exec(cfg);

        ActionDefinition echo_def;
        echo_def.name = "safe_echo";
        echo_def.kind = ActionKind::Program;
        echo_def.target = "echo";
        echo_def.args = {"{state.msg}"};
        echo_def.output_state_key = "echo.out";
        echo_def.condition = [](const SystemState& s) { return s.has("msg"); };
        exec.register_action(echo_def);

        ActionDefinition blocked_def;
        blocked_def.name = "blocked_prog";
        blocked_def.kind = ActionKind::Program;
        blocked_def.target = "uname";
        blocked_def.policy = ExecutionPolicy::Auto;
        exec.register_action(blocked_def);

        SystemState s;
        auto blk = exec.run_action("blocked_prog", s);
        require(blk.status == ActionStatus::Blocked, "program di luar allowlist diblokir");

        // Payload berbahaya harus diperlakukan sebagai string literal (bukan dieksekusi shell)
        s.set("msg", "halo; echo INJECTED && whoami");
        auto batch = exec.execute(s);
        require(batch.has_pending() && batch.pending.size() == 1,
                "program default menunggu konfirmasi");
        auto res = exec.confirm(batch.pending[0].request_id, &batch.state);
        require(res.ok(), "echo berhasil setelah confirm: " + res.error_message);
        require(batch.state.get_string("echo.out") == "halo; echo INJECTED && whoami",
                "anti shell-injection: payload keluar literal: " + batch.state.get_string("echo.out"));

        // 3. Timeout
        ActionDefinition slow;
        slow.name = "slow_sleep";
        slow.kind = ActionKind::Program;
        slow.target = "sleep";
        slow.args = {"5"};
        slow.policy = ExecutionPolicy::Auto;
        slow.timeout_ms = 120;
        exec.register_action(slow);

        auto tres = exec.run_action("slow_sleep", s);
        require(tres.status == ActionStatus::TimedOut, "program lambat harus TimedOut");
    }
}
#endif

} // namespace

int main() {
    std::vector<std::pair<const char*, std::function<void()>>> suite = {
        {"function Auto + bridge ke alias InstructionInjector", test_function_auto_and_alias_injection_bridge},
        {"pagar two-phase confirmation (pending -> confirm/reject)", test_two_phase_confirmation_guard},
        {"inline confirmation handler & policy Deny", test_inline_confirmation_handler_and_deny_policy},
        {"trigger aksi dari IntentResult (source=intent)", test_intent_result_trigger_bridge},
#ifndef _WIN32
        {"program eksternal: allowlist, pagar confirm, anti-injection & timeout",
         test_external_program_guard_no_shell_injection_and_timeout},
#endif
    };

    int failed = 0;
    std::cout << "=== INTENT-INJECTOR ACTION EXECUTOR TESTS (TAHAP 2) ===\n";
    for (const auto& [name, fn] : suite) {
        try { fn(); std::cout << "[PASS] " << name << "\n"; }
        catch (const std::exception& e) {
            std::cout << "[FAIL] " << name << "\n       -> " << e.what() << "\n";
            ++failed;
        }
    }
    std::cout << "=== " << (suite.size() - failed) << " PASS, " << failed << " FAIL ===\n";
    return failed == 0 ? 0 : 1;
}