#include "action-executor/action_executor.hpp"

#include <algorithm>
#include <chrono>
#include <stdexcept>
#include <utility>

#ifndef _WIN32
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace simulacrum::intent {

namespace {

std::string trim_trailing_newlines(std::string s) {
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) {
        s.pop_back();
    }
    return s;
}

std::string path_basename(const std::string& path) {
    const size_t pos = path.find_last_of("/\\");
    return (pos == std::string::npos) ? path : path.substr(pos + 1);
}

#ifndef _WIN32
void set_nonblocking(int fd) {
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

void drain_fd(int fd, std::string& dest, size_t max_bytes, bool& truncated, bool& eof) {
    char buf[4096];
    for (;;) {
        const ssize_t n = read(fd, buf, sizeof(buf));
        if (n > 0) {
            const size_t un = static_cast<size_t>(n);
            if (max_bytes == 0 || dest.size() + un <= max_bytes) {
                dest.append(buf, un);
            } else {
                if (dest.size() < max_bytes) {
                    dest.append(buf, max_bytes - dest.size());
                }
                truncated = true;
            }
        } else if (n == 0) {
            eof = true;
            return;
        } else {
            if (errno == EINTR) continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK) return;
            eof = true;
            return;
        }
    }
}
#endif

} // namespace

ActionExecutor::ActionExecutor(ExecutorConfig config)
    : config_(std::move(config)) {}

void ActionExecutor::set_arg_resolver(ArgResolverFn resolver) {
    arg_resolver_ = std::move(resolver);
}

void ActionExecutor::set_confirmation_handler(ConfirmationHandler handler) {
    confirm_handler_ = std::move(handler);
}

void ActionExecutor::register_function(std::string name, ActionFunction fn) {
    if (name.empty() || !fn) return;
    functions_[std::move(name)] = std::move(fn);
}

void ActionExecutor::unregister_function(const std::string& name) {
    functions_.erase(name);
}

bool ActionExecutor::has_function(const std::string& name) const {
    return functions_.find(name) != functions_.end();
}

void ActionExecutor::register_action(ActionDefinition def) {
    if (def.name.empty() || def.target.empty()) return;
    auto it = std::find_if(actions_.begin(), actions_.end(),
                           [&](const ActionDefinition& a) { return a.name == def.name; });
    if (it != actions_.end()) *it = std::move(def);
    else actions_.push_back(std::move(def));
    sort_actions();
}

void ActionExecutor::unregister_action(const std::string& name) {
    actions_.erase(std::remove_if(actions_.begin(), actions_.end(),
                                  [&](const ActionDefinition& a) { return a.name == name; }),
                   actions_.end());
}

void ActionExecutor::clear_actions() { actions_.clear(); }

bool ActionExecutor::has_action(const std::string& name) const {
    return std::any_of(actions_.begin(), actions_.end(),
                       [&](const ActionDefinition& a) { return a.name == name; });
}

void ActionExecutor::sort_actions() {
    std::stable_sort(actions_.begin(), actions_.end(),
                     [](const ActionDefinition& a, const ActionDefinition& b) {
                         return a.priority > b.priority;
                     });
}

ExecutionPolicy ActionExecutor::effective_policy(const ActionDefinition& def) const {
    if (def.policy != ExecutionPolicy::Inherit) return def.policy;
    return (def.kind == ActionKind::Program)
               ? config_.default_program_policy
               : config_.default_function_policy;
}

bool ActionExecutor::is_program_allowed(const std::string& target) const {
    if (!config_.allow_external_programs || target.empty()) return false;
    if (config_.allowed_programs.empty()) return true;

    const std::string base = path_basename(target);
    for (const auto& allowed : config_.allowed_programs) {
        if (allowed.empty()) continue;
        if (allowed == target) return true;
        // Jika entri allowlist berupa nama command tanpa path, cocokkan dengan basename
        if (allowed.find('/') == std::string::npos && allowed.find('\\') == std::string::npos) {
            if (base == allowed) return true;
        }
    }
    return false;
}

std::string ActionExecutor::resolve_arg(const std::string& tpl, const SystemState& state) const {
    if (!config_.expand_args_with_aliases) return tpl;
    if (arg_resolver_) return arg_resolver_(tpl, state);

    std::string out;
    size_t i = 0;
    while (i < tpl.size()) {
        if (tpl[i] == '{') {
            const size_t close = tpl.find('}', i + 1);
            if (close != std::string::npos) {
                const std::string token = tpl.substr(i + 1, close - i - 1);
                const size_t bar = token.find('|');
                const std::string name = bar == std::string::npos ? token : token.substr(0, bar);
                const std::string fallback = bar == std::string::npos ? "" : token.substr(bar + 1);
                if (name.rfind("state.", 0) == 0 && name.size() > 6) {
                    const std::string key = name.substr(6);
                    if (state.has(key)) out += state.get_string(key);
                    else if (bar != std::string::npos) out += fallback;
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(tpl[i]);
        ++i;
    }
    return out;
}

ExecutionBatch ActionExecutor::execute(const SystemState& state, const ActivationMap& activations) {
    const auto t0 = std::chrono::steady_clock::now();
    ExecutionBatch batch;
    batch.state = state;

    if (!config_.enabled) {
        batch.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        return batch;
    }

    int matched = 0;
    for (const auto& def : actions_) {
        if (config_.max_actions_per_run > 0 && matched >= config_.max_actions_per_run) break;
        if (!def.has_auto_trigger()) continue;

        bool fires = true;
        if (!def.trigger.empty()) {
            fires = evaluate_trigger(def.trigger, batch.state, activations);
        }
        if (fires && def.condition) {
            fires = def.condition(batch.state);
        }
        if (!fires) continue;

        auto res = evaluate_and_dispatch(def, batch.state, &batch.pending);
        batch.results.push_back(std::move(res));
        ++matched;
    }

    batch.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return batch;
}

ExecutionBatch ActionExecutor::execute(const IntentResult& intent_result) {
    ActivationMap act;
    for (const auto& m : intent_result.matches) {
        act[m.key] = IntentActivation{m.accepted, m.score};
    }
    for (const auto& m : intent_result.state_matches) {
        act[m.key] = IntentActivation{m.accepted, m.score};
    }
    return execute(intent_result.state, act);
}

ActionResult ActionExecutor::run_action(const std::string& action_name,
                                        SystemState& state,
                                        const ActivationMap& activations) {
    (void)activations;
    if (!config_.enabled) {
        ActionResult r;
        r.action_name   = action_name;
        r.status        = ActionStatus::Disabled;
        r.error_message = "ActionExecutor sedang dinonaktifkan";
        return r;
    }
    auto it = std::find_if(actions_.begin(), actions_.end(),
                           [&](const ActionDefinition& a) { return a.name == action_name; });
    if (it == actions_.end()) {
        ActionResult r;
        r.action_name   = action_name;
        r.status        = ActionStatus::NotFound;
        r.error_message = "aksi tidak terdaftar: " + action_name;
        return r;
    }
    return evaluate_and_dispatch(*it, state, nullptr);
}

ActionResult ActionExecutor::evaluate_and_dispatch(const ActionDefinition& def,
                                                   SystemState& state,
                                                   std::vector<PendingAction>* pending_out) {
    ActionResult res;
    res.action_name = def.name;
    res.kind        = def.kind;
    res.target      = def.target;

    // [Pagar 1] Policy Deny
    const ExecutionPolicy pol = effective_policy(def);
    if (pol == ExecutionPolicy::Deny) {
        res.status        = ActionStatus::Denied;
        res.error_message = "eksekusi ditolak oleh policy (Deny)";
        write_result_to_state(def, res, state);
        return res;
    }

    // [Pagar 2] Allowlist & master switch program eksternal
    if (def.kind == ActionKind::Program && !is_program_allowed(def.target)) {
        res.status = ActionStatus::Blocked;
        res.error_message = config_.allow_external_programs
                                ? ("program tidak ada dalam allowlist: " + def.target)
                                : "eksekusi program eksternal dinonaktifkan (allow_external_programs=false)";
        write_result_to_state(def, res, state);
        return res;
    }

    // Resolve argumen & working_dir sekali saja (snapshot anti-TOCTOU)
    std::vector<std::string> resolved_args;
    resolved_args.reserve(def.args.size());
    for (const auto& a : def.args) {
        resolved_args.push_back(resolve_arg(a, state));
    }
    std::map<std::string, std::string> resolved_named;
    for (const auto& [k, v] : def.named_args) {
        resolved_named[k] = resolve_arg(v, state);
    }
    const std::string resolved_cwd =
        def.working_dir.empty() ? "" : resolve_arg(def.working_dir, state);

    // [Pagar 3] Policy RequireConfirmation
    if (pol == ExecutionPolicy::RequireConfirmation) {
        const std::string req_id =
            "act-" + std::to_string(next_request_id_.fetch_add(1, std::memory_order_relaxed));

        PendingAction info;
        info.request_id          = req_id;
        info.action_name         = def.name;
        info.kind                = def.kind;
        info.target              = def.target;
        info.resolved_args       = resolved_args;
        info.resolved_named_args = resolved_named;
        info.working_dir         = resolved_cwd;
        info.description         = def.description;
        info.reason              = "memerlukan konfirmasi sebelum menjalankan " +
                                   std::string(action_kind_name(def.kind)) + " '" + def.target + "'";

        ConfirmationDecision decision = ConfirmationDecision::Defer;
        if (confirm_handler_) {
            decision = confirm_handler_(info);
        }

        if (decision == ConfirmationDecision::Reject) {
            res.status        = ActionStatus::Rejected;
            res.error_message = "eksekusi ditolak oleh konfirmasi";
            write_result_to_state(def, res, state);
            return res;
        }
        if (decision == ConfirmationDecision::Defer) {
            PendingEntry entry;
            entry.info           = info;
            entry.def            = def;
            entry.state_snapshot = state;
            {
                std::lock_guard<std::mutex> lock(pending_mutex_);
                pending_[req_id] = std::move(entry);
            }
            if (pending_out) pending_out->push_back(info);
            res.status          = ActionStatus::PendingConfirmation;
            res.confirmation_id = req_id;
            res.error_message   = info.reason;
            write_result_to_state(def, res, state);
            return res;
        }
        // ConfirmationDecision::Approve -> lanjut eksekusi di bawah
    }

    res = invoke_now(def, resolved_args, resolved_named, resolved_cwd, state);
    write_result_to_state(def, res, state);
    return res;
}

ActionResult ActionExecutor::confirm(const std::string& request_id, SystemState* state_to_update) {
    PendingEntry entry;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        auto it = pending_.find(request_id);
        if (it == pending_.end()) {
            ActionResult r;
            r.status        = ActionStatus::NotFound;
            r.error_message = "request konfirmasi tidak ditemukan: " + request_id;
            return r;
        }
        entry = std::move(it->second);
        pending_.erase(it);
    }

    if (!config_.enabled) {
        ActionResult r;
        r.action_name   = entry.def.name;
        r.kind          = entry.def.kind;
        r.target        = entry.def.target;
        r.status        = ActionStatus::Disabled;
        r.error_message = "ActionExecutor sedang dinonaktifkan";
        return r;
    }

    // Validasi ulang allowlist bila config berubah sebelum konfirmasi
    if (entry.def.kind == ActionKind::Program && !is_program_allowed(entry.def.target)) {
        ActionResult r;
        r.action_name   = entry.def.name;
        r.kind          = entry.def.kind;
        r.target        = entry.def.target;
        r.status        = ActionStatus::Blocked;
        r.error_message = "program diblokir oleh konfigurasi saat ini";
        if (state_to_update) write_result_to_state(entry.def, r, *state_to_update);
        return r;
    }

    const SystemState& eval_state = state_to_update ? *state_to_update : entry.state_snapshot;
    auto res = invoke_now(entry.def, entry.info.resolved_args, entry.info.resolved_named_args,
                          entry.info.working_dir, eval_state);
    res.confirmation_id = request_id;
    if (state_to_update) {
        write_result_to_state(entry.def, res, *state_to_update);
    }
    return res;
}

ActionResult ActionExecutor::reject(const std::string& request_id, const std::string& reason) {
    PendingEntry entry;
    {
        std::lock_guard<std::mutex> lock(pending_mutex_);
        auto it = pending_.find(request_id);
        if (it == pending_.end()) {
            ActionResult r;
            r.status        = ActionStatus::NotFound;
            r.error_message = "request konfirmasi tidak ditemukan: " + request_id;
            return r;
        }
        entry = std::move(it->second);
        pending_.erase(it);
    }

    ActionResult r;
    r.action_name     = entry.def.name;
    r.kind            = entry.def.kind;
    r.target          = entry.def.target;
    r.status          = ActionStatus::Rejected;
    r.confirmation_id = request_id;
    r.error_message   = reason.empty() ? "eksekusi dibatalkan oleh pengguna" : reason;
    return r;
}

std::vector<PendingAction> ActionExecutor::pending_actions() const {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    std::vector<PendingAction> out;
    out.reserve(pending_.size());
    for (const auto& [_, entry] : pending_) out.push_back(entry.info);
    std::sort(out.begin(), out.end(),
              [](const PendingAction& a, const PendingAction& b) {
                  return a.request_id < b.request_id;
              });
    return out;
}

bool ActionExecutor::has_pending(const std::string& request_id) const {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    return pending_.find(request_id) != pending_.end();
}

size_t ActionExecutor::pending_count() const {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    return pending_.size();
}

void ActionExecutor::clear_pending() {
    std::lock_guard<std::mutex> lock(pending_mutex_);
    pending_.clear();
}

ActionResult ActionExecutor::invoke_now(const ActionDefinition& def,
                                        const std::vector<std::string>& resolved_args,
                                        const std::map<std::string, std::string>& resolved_named_args,
                                        const std::string& working_dir,
                                        const SystemState& state) {
    if (def.kind == ActionKind::Function) {
        return invoke_function(def, resolved_args, resolved_named_args, state);
    }
    return invoke_program(def, resolved_args, working_dir);
}

ActionResult ActionExecutor::invoke_function(const ActionDefinition& def,
                                             const std::vector<std::string>& resolved_args,
                                             const std::map<std::string, std::string>& resolved_named_args,
                                             const SystemState& state) {
    const auto t0 = std::chrono::steady_clock::now();
    ActionResult res;
    res.action_name = def.name;
    res.kind        = ActionKind::Function;
    res.target      = def.target;

    auto it = functions_.find(def.target);
    if (it == functions_.end()) {
        res.status        = ActionStatus::NotFound;
        res.error_message = "fungsi tidak terdaftar: " + def.target;
        res.elapsed_ms = std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now() - t0).count();
        return res;
    }

    try {
        FunctionCallContext ctx{def.name, def.target, resolved_args, resolved_named_args, state};
        auto out = it->second(ctx);
        res.exit_code     = out.exit_code;
        res.output        = std::move(out.output);
        res.error_message = std::move(out.error);
        res.state_updates = std::move(out.state_updates);
        res.status        = out.ok ? ActionStatus::Success : ActionStatus::Failed;
    } catch (const std::exception& e) {
        res.status        = ActionStatus::Error;
        res.exit_code     = -1;
        res.error_message = e.what();
    } catch (...) {
        res.status        = ActionStatus::Error;
        res.exit_code     = -1;
        res.error_message = "exception tidak dikenal saat menjalankan fungsi";
    }

    res.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return res;
}

ActionResult ActionExecutor::invoke_program(const ActionDefinition& def,
                                            const std::vector<std::string>& resolved_args,
                                            const std::string& working_dir) {
    const auto t0 = std::chrono::steady_clock::now();
    ActionResult res;
    res.action_name = def.name;
    res.kind        = ActionKind::Program;
    res.target      = def.target;

#ifdef _WIN32
    (void)resolved_args;
    (void)working_dir;
    res.status        = ActionStatus::Error;
    res.exit_code     = -1;
    res.error_message = "eksekusi program eksternal belum diimplementasikan untuk Windows";
    res.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return res;
#else
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0) {
        res.status        = ActionStatus::Error;
        res.exit_code     = -1;
        res.error_message = "gagal membuat stdout pipe";
        return res;
    }
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        res.status        = ActionStatus::Error;
        res.exit_code     = -1;
        res.error_message = "gagal membuat stderr pipe";
        return res;
    }

    // Siapkan argv tanpa shell (mencegah command injection)
    std::vector<std::string> arg_storage;
    arg_storage.reserve(resolved_args.size() + 1);
    arg_storage.push_back(def.target);
    for (const auto& a : resolved_args) arg_storage.push_back(a);

    std::vector<char*> argv;
    argv.reserve(arg_storage.size() + 1);
    for (auto& s : arg_storage) argv.push_back(s.data());
    argv.push_back(nullptr);

    const pid_t pid = fork();
    if (pid < 0) {
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);
        res.status        = ActionStatus::Error;
        res.exit_code     = -1;
        res.error_message = "fork() gagal";
        return res;
    }

    if (pid == 0) {
        // Child process
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]); close(out_pipe[1]);
        close(err_pipe[0]); close(err_pipe[1]);

        if (!working_dir.empty()) {
            if (chdir(working_dir.c_str()) != 0) _exit(126);
        }
        execvp(argv[0], argv.data());
        _exit(127);
    }

    // Parent process
    close(out_pipe[1]);
    close(err_pipe[1]);
    set_nonblocking(out_pipe[0]);
    set_nonblocking(err_pipe[0]);

    const int timeout_ms = (def.timeout_ms > 0) ? def.timeout_ms : config_.default_timeout_ms;
    const auto deadline = t0 + std::chrono::milliseconds(timeout_ms > 0 ? timeout_ms : 60000);

    bool out_eof = false;
    bool err_eof = false;
    bool timed_out = false;

    while (!out_eof || !err_eof) {
        struct pollfd fds[2];
        nfds_t nfds = 0;
        int out_idx = -1;
        int err_idx = -1;
        if (!out_eof) {
            out_idx = static_cast<int>(nfds);
            fds[nfds++] = {out_pipe[0], POLLIN, 0};
        }
        if (!err_eof) {
            err_idx = static_cast<int>(nfds);
            fds[nfds++] = {err_pipe[0], POLLIN, 0};
        }

        int wait_ms = -1;
        if (timeout_ms > 0) {
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                timed_out = true;
                break;
            }
            wait_ms = static_cast<int>(
                std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
            if (wait_ms < 1) wait_ms = 1;
        }

        const int pr = poll(fds, nfds, wait_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            timed_out = true;
            break;
        }
        if (out_idx >= 0 && (fds[out_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain_fd(out_pipe[0], res.output, config_.max_output_bytes, res.output_truncated, out_eof);
        }
        if (err_idx >= 0 && (fds[err_idx].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain_fd(err_pipe[0], res.stderr_output, config_.max_output_bytes, res.output_truncated, err_eof);
        }
    }

    close(out_pipe[0]);
    close(err_pipe[0]);

    int wstatus = 0;
    if (timed_out) {
        kill(pid, SIGTERM);
        bool reaped = false;
        for (int i = 0; i < 10; ++i) {
            const pid_t w = waitpid(pid, &wstatus, WNOHANG);
            if (w == pid) { reaped = true; break; }
            usleep(5000); // 5ms
        }
        if (!reaped) {
            kill(pid, SIGKILL);
            while (waitpid(pid, &wstatus, 0) < 0 && errno == EINTR) {}
        }
        res.status        = ActionStatus::TimedOut;
        res.exit_code     = -1;
        res.error_message = "program melewati batas timeout (" + std::to_string(timeout_ms) + " ms)";
    } else {
        while (waitpid(pid, &wstatus, 0) < 0 && errno == EINTR) {}
        if (WIFEXITED(wstatus)) {
            res.exit_code = WEXITSTATUS(wstatus);
        } else if (WIFSIGNALED(wstatus)) {
            res.exit_code = 128 + WTERMSIG(wstatus);
        } else {
            res.exit_code = -1;
        }

        if (res.exit_code == 0) {
            res.status = ActionStatus::Success;
        } else {
            res.status = ActionStatus::Failed;
            if (res.exit_code == 127 && res.stderr_output.empty()) {
                res.error_message = "program tidak ditemukan atau gagal dieksekusi: " + def.target;
            } else if (!res.stderr_output.empty()) {
                res.error_message = trim_trailing_newlines(res.stderr_output);
            } else {
                res.error_message = "program keluar dengan exit code " + std::to_string(res.exit_code);
            }
        }
    }

    res.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - t0).count();
    return res;
#endif
}

void ActionExecutor::write_result_to_state(const ActionDefinition& def,
                                           const ActionResult& res,
                                           SystemState& state) const {
    if (config_.write_diagnostics_to_state) {
        state.set("exec." + def.name + ".status", action_status_name(res.status));
        state.set("exec." + def.name + ".exit_code", res.exit_code);
        if (res.is_pending() && !res.confirmation_id.empty()) {
            state.set("exec." + def.name + ".confirmation_id", res.confirmation_id);
        }
    }
    if (res.ok()) {
        const std::string out_val = def.trim_output ? trim_trailing_newlines(res.output) : res.output;
        if (config_.write_diagnostics_to_state) {
            state.set("exec." + def.name + ".output", out_val);
        }
        if (!def.output_state_key.empty()) {
            state.set(def.output_state_key, out_val);
        }
        for (const auto& [k, v] : res.state_updates) {
            state.set(k, v);
        }
    }
}

} // namespace simulacrum::intent