#include "fd_stream_transport.hpp"
#include <chrono>
#include <fcntl.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <vector>
namespace simulacrum::nexus {
namespace {
class SubprocessTransport final:public detail::FdStreamTransport {
public:
 explicit SubprocessTransport(SubprocessTransportConfig c):FdStreamTransport(-1,-1,false,c.framing,c.max_frame_bytes,"subprocess"),config_(std::move(c)){}
 ~SubprocessTransport() override { close(); }
 Result<void> open() override {
#ifndef __unix__
   return Result<void>::failure(NexusStatus::UnsupportedCapability,"subprocess transport requires POSIX");
#else
   if(config_.command.empty())return Result<void>::failure(NexusStatus::InvalidArgument,"empty command");
   int input[2]={-1,-1},output[2]={-1,-1},err[2]={-1,-1},execp[2]={-1,-1};
   auto close_pair=[](int fds[2]){if(fds[0]>=0)::close(fds[0]);if(fds[1]>=0)::close(fds[1]);fds[0]=fds[1]=-1;};
   if(::pipe(input)!=0)return Result<void>::failure(NexusStatus::ProcessError,std::string("stdin pipe failed: ")+strerror(errno));
   if(::pipe(output)!=0){int e=errno;close_pair(input);return Result<void>::failure(NexusStatus::ProcessError,std::string("stdout pipe failed: ")+strerror(e));}
   if(::pipe(err)!=0){int e=errno;close_pair(input);close_pair(output);return Result<void>::failure(NexusStatus::ProcessError,std::string("stderr pipe failed: ")+strerror(e));}
   if(::pipe(execp)!=0){int e=errno;close_pair(input);close_pair(output);close_pair(err);return Result<void>::failure(NexusStatus::ProcessError,std::string("exec-error pipe failed: ")+strerror(e));}
   detail::set_cloexec(input[0]);detail::set_cloexec(input[1]);detail::set_cloexec(output[0]);detail::set_cloexec(output[1]);detail::set_cloexec(err[0]);detail::set_cloexec(err[1]);detail::set_cloexec(execp[0]);detail::set_cloexec(execp[1]);
   pid_t p=fork();if(p<0){int e=errno;close_pair(input);close_pair(output);close_pair(err);close_pair(execp);return Result<void>::failure(NexusStatus::ProcessError,std::string("fork failed: ")+strerror(e));}
   if(p==0){::close(input[1]);::close(output[0]);::close(err[0]);::close(execp[0]);dup2(input[0],STDIN_FILENO);dup2(output[1],STDOUT_FILENO);dup2(err[1],STDERR_FILENO);if(input[0]>2)::close(input[0]);if(output[1]>2)::close(output[1]);if(err[1]>2)::close(err[1]);if(!config_.working_dir.empty()&&chdir(config_.working_dir.c_str())<0){int e=errno;(void)write(execp[1],&e,sizeof(e));_exit(126);}for(auto& kv:config_.env)setenv(kv.first.c_str(),kv.second.c_str(),1);std::vector<char*> argv;argv.push_back(const_cast<char*>(config_.command.c_str()));for(auto& a:config_.args)argv.push_back(const_cast<char*>(a.c_str()));argv.push_back(nullptr);execvp(config_.command.c_str(),argv.data());int e=errno;(void)write(execp[1],&e,sizeof(e));_exit(127);}
   ::close(input[0]);input[0]=-1;::close(output[1]);output[1]=-1;::close(err[1]);err[1]=-1;::close(execp[1]);execp[1]=-1;int child_error=0;ssize_t got;do{got=read(execp[0],&child_error,sizeof(child_error));}while(got<0&&errno==EINTR);::close(execp[0]);execp[0]=-1;if(got>0){close_pair(input);close_pair(output);close_pair(err);waitpid(p,nullptr,0);return Result<void>::failure(NexusStatus::ProcessError,std::string("child launch failed: ")+strerror(child_error));}
   pid_=p;stdin_fd_=input[1];stderr_fd_=err[0];stderr_stop_=false;auto base=FdStreamTransport::open_with_fds(output[0],input[1]);if(!base){FdStreamTransport::close();close_pair(err);terminate_child();return base;}input[1]=-1;output[0]=-1;err[0]=-1;stderr_thread_=std::thread([this]{drain_stderr();});return Result<void>::success();
#endif
 }
 void close() override {FdStreamTransport::close();if(pid_>0){int status;auto until=std::chrono::steady_clock::now()+std::chrono::milliseconds(std::max<int64_t>(0,config_.graceful_stop_ms));while(std::chrono::steady_clock::now()<until){pid_t r=waitpid(pid_,&status,WNOHANG);if(r==pid_){pid_=-1;break;}std::this_thread::sleep_for(std::chrono::milliseconds(10));}if(pid_>0){kill(pid_,SIGTERM);std::this_thread::sleep_for(std::chrono::milliseconds(100));if(waitpid(pid_,&status,WNOHANG)==0)kill(pid_,SIGKILL);while(waitpid(pid_,&status,0)<0&&errno==EINTR){}pid_=-1;}}if(stderr_thread_.joinable()&&stderr_thread_.get_id()!=std::this_thread::get_id())stderr_thread_.join();if(stderr_fd_>=0){::close(stderr_fd_);stderr_fd_=-1;}stdin_fd_=-1;}
private:
 void drain_stderr(){std::string line;char b[1024];for(;;){ssize_t n=read(stderr_fd_,b,sizeof(b));if(n>0){for(ssize_t i=0;i<n;i++){if(b[i]=='\n'){if(config_.on_stderr_line)config_.on_stderr_line(line);line.clear();}else line.push_back(b[i]);}continue;}if(n<0&&errno==EINTR)continue;break;}if(!line.empty()&&config_.on_stderr_line)config_.on_stderr_line(line);}
 void terminate_child(){if(pid_>0){kill(pid_,SIGKILL);while(waitpid(pid_,nullptr,0)<0&&errno==EINTR){}pid_=-1;}}
 SubprocessTransportConfig config_;pid_t pid_=-1;int stderr_fd_=-1,stdin_fd_=-1;std::atomic<bool>stderr_stop_{false};std::thread stderr_thread_;
};
}
ITransport::Ptr create_subprocess_stdio_transport(const SubprocessTransportConfig& c){return std::make_shared<SubprocessTransport>(c);}
}
