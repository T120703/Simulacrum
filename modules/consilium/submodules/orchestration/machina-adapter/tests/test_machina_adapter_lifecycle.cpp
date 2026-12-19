#include "consilium/runtime/machina_embedding_adapter.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <future>
#include <iostream>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>

namespace {
thread_local bool fail_next_allocation = false;
}

void* operator new(std::size_t size) {
    if (fail_next_allocation) {
        fail_next_allocation = false;
        throw std::bad_alloc();
    }
    if (void* memory = std::malloc(size ? size : 1)) return memory;
    throw std::bad_alloc();
}
void* operator new[](std::size_t size) { return ::operator new(size); }
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete[](void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
void operator delete[](void* memory, std::size_t) noexcept { std::free(memory); }

using namespace simulacrum;
using namespace std::chrono_literals;

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

machina::ModelConfig model_config(const std::string& path) {
    machina::ModelConfig config;
    config.path = path;
    config.backend = "llama_cpp";
    config.modality = machina::Modality::Embedding;
    return config;
}

void shutdown_waits_for_generation_without_holding_state_lock(const std::string& path,
                                                              bool batch) {
    auto runtime = std::make_shared<machina::Machina>();
    machina::MachinaConfig env;
    env.default_backends.embedding = "llama_cpp";
    env.batch_pool.enabled = false;
    runtime->configure(machina::ConfigSource<machina::MachinaConfig>(env));
    consilium::runtime::MachinaEmbeddingAdapter adapter;
    require(adapter.initialize_shared(runtime, model_config(path)), "real model probe failed");

    std::mutex mutex;
    std::condition_variable cv;
    bool entered = false;
    bool release = false;
    const auto subscription = runtime->subscribe([&](const machina::GenerateEvent& event) {
        if (event.kind != machina::EventKind::Started) return;
        std::unique_lock<std::mutex> lock(mutex);
        entered = true;
        cv.notify_all();
        cv.wait(lock, [&] { return release; });
    });
    auto generation = std::async(std::launch::async, [&] {
        if (batch) {
            auto values = adapter.embed_batch({"lifecycle regression text", ""});
            return values.size() == 2 && !values[0].empty() && values[1].empty();
        }
        return !adapter.embed("lifecycle regression text").empty();
    });
    {
        std::unique_lock<std::mutex> lock(mutex);
        if (!cv.wait_for(lock, 30s, [&] { return entered; })) {
            release = true;
            cv.notify_all();
            generation.wait();
            throw std::runtime_error("real embedding generation never reached Started");
        }
    }

    auto shutting_down = std::async(std::launch::async, [&] { adapter.shutdown(); });
    // The adapter's state must remain queryable even while shutdown waits for a live call.
    auto read_state = std::async(std::launch::async, [&] {
        const auto deadline = std::chrono::steady_clock::now() + 2s;
        while (std::chrono::steady_clock::now() < deadline) {
            if (!adapter.ready()) return true;
            std::this_thread::yield();
        }
        return false;
    });
    const bool state_was_queryable = read_state.wait_for(2100ms) == std::future_status::ready;
    const bool shutdown_waited = shutting_down.wait_for(100ms) == std::future_status::timeout;
    {
        std::lock_guard<std::mutex> lock(mutex);
        release = true;
    }
    cv.notify_all();
    const bool embedding_completed = generation.get();
    shutting_down.get();
    const bool became_not_ready = read_state.get();
    runtime->unsubscribe(subscription);
    require(state_was_queryable && became_not_ready,
            "shutdown held adapter state lock across blocked generation");
    require(shutdown_waited, "shutdown did not wait for the in-flight generation");
    require(embedding_completed, "shutdown interrupted an already in-flight embedding");
    require(!adapter.ready(), "adapter remained ready after shutdown");
}

void generation_callback_can_shutdown_its_adapter(const std::string& path, bool batch) {
    auto runtime = std::make_shared<machina::Machina>();
    machina::MachinaConfig env;
    env.default_backends.embedding = "llama_cpp";
    env.batch_pool.enabled = false;
    runtime->configure(machina::ConfigSource<machina::MachinaConfig>(env));
    consilium::runtime::MachinaEmbeddingAdapter adapter;
    require(adapter.initialize_shared(runtime, model_config(path)), "callback test model probe failed");
    std::atomic<bool> called{false};
    const auto subscription = runtime->subscribe([&](const machina::GenerateEvent& event) {
        if (event.kind == machina::EventKind::Started && !called.exchange(true))
            adapter.shutdown();
    });
    const bool completed = batch
        ? !adapter.embed_batch({"callback lifecycle text"})[0].empty()
        : !adapter.embed("callback lifecycle text").empty();
    runtime->unsubscribe(subscription);
    require(called.load(), "generation callback was never invoked");
    require(completed && !adapter.ready(), "callback shutdown interrupted active generation");
}

void probe_callback_shutdown_is_safe(const std::string& path) {
    auto runtime = std::make_shared<machina::Machina>();
    machina::MachinaConfig env;
    env.default_backends.embedding = "llama_cpp";
    env.batch_pool.enabled = false;
    runtime->configure(machina::ConfigSource<machina::MachinaConfig>(env));
    consilium::runtime::MachinaEmbeddingAdapter adapter;
    std::atomic<bool> callback_called{false};
    const auto subscription = runtime->subscribe([&](const machina::GenerateEvent& event) {
        if (event.kind == machina::EventKind::Started) {
            callback_called.store(true);
            adapter.shutdown();
        }
    });
    const bool initialized = adapter.initialize_shared(runtime, model_config(path));
    runtime->unsubscribe(subscription);
    require(callback_called.load(), "real model probe did not invoke callback");
    require(!initialized && !adapter.ready(), "probe callback shutdown was ignored");
}

void shared_probe_allocation_exception_resets_adapter() {
    auto runtime = std::make_shared<machina::Machina>();
    consilium::runtime::MachinaEmbeddingAdapter adapter;
    auto config = model_config(std::string(256, 'x'));
    fail_next_allocation = true;
    bool initialized = false;
    try {
        initialized = adapter.initialize_shared(runtime, config);
    } catch (...) {
        fail_next_allocation = false;
        throw std::runtime_error("initialize_shared propagated a probe allocation exception");
    }
    require(!fail_next_allocation, "allocation injection did not reach shared probe");
    require(!initialized && !adapter.ready() && adapter.dimension() == 0,
            "shared probe exception did not reset adapter");
}

void shared_probe_failure_resets_adapter() {
    auto runtime = std::make_shared<machina::Machina>();
    consilium::runtime::MachinaEmbeddingAdapter adapter;
    auto config = model_config("/nonexistent/machina-adapter-model.gguf");
    require(!adapter.initialize_shared(runtime, config), "missing shared model accepted");
    require(!adapter.ready() && adapter.dimension() == 0, "failed shared probe retained adapter state");
    require(adapter.embed("test").empty(), "failed shared probe returned embedding");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--probe-callback") {
            const char* path = std::getenv("SIMULACRUM_CONSILIUM_EMB_MODEL");
            if (!path || !*path) return 77;
            probe_callback_shutdown_is_safe(path);
            return 0;
        }
        if (argc == 2 && std::string(argv[1]) == "--generation-callback") {
            const char* path = std::getenv("SIMULACRUM_CONSILIUM_EMB_MODEL");
            if (!path || !*path) return 77;
            generation_callback_can_shutdown_its_adapter(path, false);
            generation_callback_can_shutdown_its_adapter(path, true);
            return 0;
        }
        shared_probe_failure_resets_adapter();
        shared_probe_allocation_exception_resets_adapter();
        const char* path = std::getenv("SIMULACRUM_CONSILIUM_EMB_MODEL");
        if (!path || !*path) {
            std::cout << "SKIP live lifecycle: set SIMULACRUM_CONSILIUM_EMB_MODEL\n";
            return 0;
        }
        shutdown_waits_for_generation_without_holding_state_lock(path, false);
        shutdown_waits_for_generation_without_holding_state_lock(path, true);
        std::cout << "Machina adapter lifecycle tests passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << "Machina adapter lifecycle failure: " << error.what() << '\n';
        return 1;
    }
}
