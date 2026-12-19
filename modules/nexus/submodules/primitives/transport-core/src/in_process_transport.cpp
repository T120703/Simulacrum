#include "nexus/transport/transport.hpp"

#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace simulacrum::nexus {

const char* transport_state_name(TransportState state) noexcept {
    switch (state) {
        case TransportState::Disconnected: return "disconnected";
        case TransportState::Connecting: return "connecting";
        case TransportState::Connected: return "connected";
        case TransportState::Closing: return "closing";
        case TransportState::Closed: return "closed";
        case TransportState::Failed: return "failed";
    }
    return "failed";
}

namespace {

class InProcessEndpoint final : public ITransport {
public:
    explicit InProcessEndpoint(InProcessConfig config) : config_(config) {}
    ~InProcessEndpoint() override { close(); }

    void connect(std::weak_ptr<InProcessEndpoint> peer) { peer_ = std::move(peer); }

    Result<void> open() override {
        StateHandler callback;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (state_ == TransportState::Closed) {
                return Result<void>::failure(NexusStatus::Closed, "transport is closed");
            }
            state_ = TransportState::Connected;
            callback = state_handler_;
        }
        if (callback) callback(TransportState::Connected, {});
        return Result<void>::success();
    }

    void close() override {
        auto peer = peer_.lock();
        std::thread worker;
        StateHandler self_callback;
        StateHandler peer_callback;
        bool notify_self = false;
        bool notify_peer = false;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (state_ != TransportState::Closed) {
                state_ = TransportState::Closed;
                stopping_ = true;
                queue_.clear();
                self_callback = state_handler_;
                notify_self = true;
            }
            condition_.notify_all();
            if (worker_.joinable()) {
                if (worker_.get_id() == std::this_thread::get_id()) worker_.detach();
                else worker = std::move(worker_);
            }
        }

        if (peer && peer.get() != this) {
            {
                std::lock_guard<std::mutex> lock(peer->mutex_);
                if (peer->state_ != TransportState::Closed) {
                    peer->state_ = TransportState::Closed;
                    peer->stopping_ = true;
                    peer->queue_.clear();
                    peer_callback = peer->state_handler_;
                    notify_peer = true;
                }
                peer->condition_.notify_all();
            }
        }

        if (notify_self && self_callback) self_callback(TransportState::Closed, "closed");
        if (notify_peer && peer_callback) peer_callback(TransportState::Closed, "peer closed");
        if (worker.joinable()) worker.join();
    }

    TransportState state() const noexcept override {
        std::lock_guard<std::mutex> lock(mutex_);
        return state_;
    }

    Result<void> send(IoEnvelope envelope) override {
        auto peer = peer_.lock();
        if (!peer) return Result<void>::failure(NexusStatus::NotConnected, "peer unavailable");
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (state_ != TransportState::Connected) {
                return Result<void>::failure(NexusStatus::NotConnected, "transport not open");
            }
        }

        EnvelopeHandler callback;
        {
            std::lock_guard<std::mutex> lock(peer->mutex_);
            if (peer->state_ != TransportState::Connected) {
                return Result<void>::failure(NexusStatus::NotConnected, "peer not open");
            }
            if (peer->config_.async_dispatch) {
                const size_t depth = peer->config_.max_queue_depth == 0 ? 1 : peer->config_.max_queue_depth;
                if (peer->queue_.size() >= depth) {
                    return Result<void>::failure(NexusStatus::BackpressureDropped, "in-process queue full");
                }
                peer->queue_.push_back(std::move(envelope));
                if (!peer->worker_.joinable()) {
                    peer->worker_ = std::thread([target = peer.get()] { target->dispatch(); });
                }
                peer->condition_.notify_one();
                return Result<void>::success();
            }
            callback = peer->receive_handler_;
        }
        if (callback) callback(std::move(envelope));
        return Result<void>::success();
    }

    void set_receive_handler(EnvelopeHandler handler) override {
        std::lock_guard<std::mutex> lock(mutex_);
        receive_handler_ = std::move(handler);
    }

    void set_state_handler(StateHandler handler) override {
        std::lock_guard<std::mutex> lock(mutex_);
        state_handler_ = std::move(handler);
    }

    std::string transport_name() const override { return "in-process"; }

private:
    void dispatch() {
        for (;;) {
            IoEnvelope envelope;
            EnvelopeHandler callback;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                condition_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (queue_.empty() && stopping_) return;
                envelope = std::move(queue_.front());
                queue_.pop_front();
                callback = receive_handler_;
            }
            if (callback) callback(std::move(envelope));
        }
    }

    InProcessConfig config_;
    std::weak_ptr<InProcessEndpoint> peer_;
    mutable std::mutex mutex_;
    std::condition_variable condition_;
    std::deque<IoEnvelope> queue_;
    EnvelopeHandler receive_handler_;
    StateHandler state_handler_;
    TransportState state_ = TransportState::Disconnected;
    bool stopping_ = false;
    std::thread worker_;
};

} // namespace

InProcessPair create_in_process_transport_pair(const InProcessConfig& config) {
    auto host = std::make_shared<InProcessEndpoint>(config);
    auto endpoint = std::make_shared<InProcessEndpoint>(config);
    host->connect(endpoint);
    endpoint->connect(host);
    return {host, endpoint};
}

} // namespace simulacrum::nexus
