#pragma once
#include "nexus/transport/transport.hpp"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>
#include <algorithm>
#include <mutex>
#include <thread>
#include <condition_variable>

namespace simulacrum::nexus::detail {
inline void ignore_sigpipe_once() { static std::once_flag once; std::call_once(once, [] { std::signal(SIGPIPE, SIG_IGN); }); }
inline bool set_nonblocking(int fd) { int flags=fcntl(fd,F_GETFL,0); return flags>=0 && fcntl(fd,F_SETFL,flags|O_NONBLOCK)==0; }
inline void set_cloexec(int fd) { int f=fcntl(fd,F_GETFD); if(f>=0) fcntl(fd,F_SETFD,f|FD_CLOEXEC); }

class FdStreamTransport : public ITransport {
public:
    FdStreamTransport(int read_fd,int write_fd,bool socket_fd,FramingMode mode,size_t max_frame,std::string name,bool own_fds=true)
      : read_fd_(read_fd),write_fd_(write_fd),socket_fd_(socket_fd),own_fds_(own_fds),decoder_(mode,max_frame),name_(std::move(name)) { ignore_sigpipe_once(); }
    ~FdStreamTransport() override { close(); }
    Result<void> open_with_fds(int read_fd,int write_fd){read_fd_=read_fd;write_fd_=write_fd;own_fds_=true;return FdStreamTransport::open();}
    Result<void> open() override { StateHandler cb; {std::lock_guard<std::mutex> l(m_); if(state_==TransportState::Connected)return Result<void>::success(); if(state_==TransportState::Closed)return Result<void>::failure(NexusStatus::Closed,"transport closed"); if(read_fd_<0||write_fd_<0)return Result<void>::failure(NexusStatus::UnsupportedCapability,"invalid POSIX file descriptors"); if(own_fds_&&(!set_nonblocking(read_fd_)||!set_nonblocking(write_fd_)))return fail_locked("cannot configure descriptors"); int p[2]; if(pipe(p)<0)return fail_locked("cannot create wake pipe"); wake_read_=p[0];wake_write_=p[1];set_nonblocking(wake_read_);set_nonblocking(wake_write_);set_cloexec(wake_read_);set_cloexec(wake_write_);state_=TransportState::Connected;stopping_=false; cb=state_handler_; try {reader_=std::thread([this]{read_loop();});}catch(...){state_=TransportState::Failed;return Result<void>::failure(NexusStatus::TransportError,"cannot start reader");}} if(cb)cb(TransportState::Connected,{});return Result<void>::success(); }
    void close() override {
        StateHandler callback;
        std::thread joiner;
        {
            std::lock_guard<std::mutex> lock(m_);
            stopping_ = true;
            if (state_ == TransportState::Connected) {
                state_ = TransportState::Closing;
                callback = state_handler_;
            }
            if (wake_write_ >= 0) {
                const char signal = 0;
                (void)::write(wake_write_, &signal, 1);
            }
            if (reader_.joinable()) {
                if (reader_.get_id() == std::this_thread::get_id()) reader_.detach();
                else joiner = std::move(reader_);
            }
        }
        if (joiner.joinable()) joiner.join();
        {
            std::lock_guard<std::mutex> lock(m_);
            if (own_fds_) {
                close_fd(read_fd_);
                if (write_fd_ != read_fd_) close_fd(write_fd_);
            }
            close_fd(wake_read_);
            close_fd(wake_write_);
            state_ = TransportState::Closed;
        }
        if (callback) callback(TransportState::Closed, "closed");
    }
    TransportState state()const noexcept override {std::lock_guard<std::mutex>l(m_);return state_;}
    Result<void> send(IoEnvelope e) override {std::vector<uint8_t> bytes;auto enc=encode_wire_frame(e,decoder_.mode());if(!enc)return Result<void>::failure(enc.status,enc.error_message);bytes=std::move(enc.value);{std::lock_guard<std::mutex>l(m_);if(state_!=TransportState::Connected)return Result<void>::failure(NexusStatus::NotConnected,"transport not open");}std::lock_guard<std::mutex>w(write_m_);size_t off=0;while(off<bytes.size()){ssize_t n;if(socket_fd_)n=::send(write_fd_,bytes.data()+off,bytes.size()-off,MSG_NOSIGNAL|MSG_DONTWAIT);else n=::write(write_fd_,bytes.data()+off,bytes.size()-off);if(n>0){off+=size_t(n);continue;}if(n<0&&errno==EINTR)continue;if(n<0&&(errno==EAGAIN||errno==EWOULDBLOCK)){pollfd p{write_fd_,POLLOUT,0};int r=poll(&p,1,1000);if(r>0)continue;}return Result<void>::failure(NexusStatus::TransportError,std::string("write failed: ")+std::strerror(errno));}return Result<void>::success();}
    void set_receive_handler(EnvelopeHandler h) override {std::lock_guard<std::mutex>l(m_);receive_handler_=std::move(h);}
    void set_state_handler(StateHandler h) override {std::lock_guard<std::mutex>l(m_);state_handler_=std::move(h);}
    std::string transport_name()const override{return name_;}
protected:
    void read_loop(){char buf[8192];for(;;){pollfd p[2]={{read_fd_,POLLIN|POLLHUP|POLLERR,0},{wake_read_,POLLIN,0}};int r=poll(p,2,-1);if(r<0){if(errno==EINTR)continue;break;}if(p[1].revents)break;if(p[0].revents&(POLLIN|POLLHUP)){ssize_t n=::read(read_fd_,buf,sizeof(buf));if(n>0){auto frames=decoder_.feed(reinterpret_cast<const uint8_t*>(buf),size_t(n));if(!frames){finish_failed(frames.error_message);break;}for(auto& e:frames.value){EnvelopeHandler cb;{std::lock_guard<std::mutex>l(m_);cb=receive_handler_;}if(cb)cb(std::move(e));}continue;}if(n<0&&(errno==EINTR||errno==EAGAIN||errno==EWOULDBLOCK))continue;break;}if(p[0].revents&POLLERR)break;}finish_closed();{std::lock_guard<std::mutex>l(m_);reader_done_=true;}reader_cv_.notify_all();}
    void finish_failed(const std::string& msg){StateHandler cb;{std::lock_guard<std::mutex>l(m_);state_=TransportState::Failed;stopping_=true;cb=state_handler_;}if(cb)cb(TransportState::Failed,msg);}
    void finish_closed(){StateHandler cb;{std::lock_guard<std::mutex>l(m_);if(state_==TransportState::Closing||state_==TransportState::Closed)return;state_=TransportState::Closed;cb=state_handler_;}if(cb)cb(TransportState::Closed,{});}
    Result<void> fail_locked(const char* msg){state_=TransportState::Failed;return Result<void>::failure(NexusStatus::TransportError,msg);}
    void close_fd(int& fd){if(fd>=0){::close(fd);fd=-1;}}
    int read_fd_,write_fd_;bool socket_fd_,own_fds_;WireFrameDecoder decoder_;std::string name_;mutable std::mutex m_;std::mutex write_m_;std::condition_variable reader_cv_;bool reader_done_=false;TransportState state_=TransportState::Disconnected;bool stopping_=false;EnvelopeHandler receive_handler_;StateHandler state_handler_;int wake_read_=-1,wake_write_=-1;std::thread reader_;
};
}
