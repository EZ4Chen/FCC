#include <fcc/factorio.hpp>
#include <fcc/cancellation.hpp>
#include <fcc/platform/measurement.hpp>
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace fcc {
bool Evaluation::available()const{
    return !root.empty()&&fs::is_regular_file(root/"FactoryBench")&&access((root/"FactoryBench").c_str(),X_OK)==0;
}
optional<int> platform::runMeasurement(const fs::path& root,const fs::path& folder,
                                      stop_token stop,Clock::time_point deadline){
    checkStop(stop);
    if(Clock::now()>=deadline)return nullopt;
    auto executable=root/"FactoryBench";
    vector<string> args{executable.string(),"verify",folder.string()};
    vector<char*> argv;
    for(auto& arg:args)argv.push_back(arg.data());
    argv.push_back(nullptr);
    auto check=[](int code){
        if(code)throw system_error(code,generic_category(),tr("无法启动 FactoryBench","Could not start FactoryBench"));
    };
    posix_spawnattr_t attributes;
    check(posix_spawnattr_init(&attributes));
    struct AttrGuard{posix_spawnattr_t& attr;~AttrGuard(){posix_spawnattr_destroy(&attr);}} attrGuard{attributes};
    posix_spawn_file_actions_t files;
    check(posix_spawn_file_actions_init(&files));
    struct FileGuard{posix_spawn_file_actions_t& f;~FileGuard(){posix_spawn_file_actions_destroy(&f);}} fileGuard{files};
    // Never change the server's working directory or process group.
    check(posix_spawn_file_actions_addchdir_np(&files,root.c_str()));
    check(posix_spawnattr_setpgroup(&attributes,0));
    check(posix_spawnattr_setflags(&attributes,POSIX_SPAWN_SETPGROUP));
    pid_t child{};
    check(posix_spawn(&child,executable.c_str(),&files,&attributes,argv.data(),environ));
    int status{};
    for(;;){
        auto rc=waitpid(child,&status,WNOHANG);
        if(rc==child)break;
        if(rc<0&&errno!=EINTR)throw system_error(errno,generic_category(),"waitpid");
        if(stop.stop_requested()||Clock::now()>=deadline){
            // The child leads a private group. Nothing in the player's game belongs to it.
            if(kill(-child,SIGKILL)<0&&errno!=ESRCH)throw system_error(errno,generic_category(),"FactoryBench");
            do{rc=waitpid(child,&status,0);}while(rc<0&&errno==EINTR);
            if(rc!=child)throw system_error(errno,generic_category(),"waitpid");
            checkStop(stop);
            return nullopt;
        }
        this_thread::sleep_until(min(deadline,Clock::now()+chrono::milliseconds(20)));
    }
    checkStop(stop);
    ensure(WIFEXITED(status),tr("FactoryBench 异常退出","FactoryBench exited unexpectedly"));
    return WEXITSTATUS(status);
}
}
