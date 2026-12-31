#include "service.hpp"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <fcntl.h>
#include <iostream>
#include <spawn.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

extern char** environ;

namespace fcc {
#ifdef __APPLE__
int menuApplication();
#endif
namespace {
const char* environment(const char* key){
    auto* value=std::getenv(key);
    return value&&*value?value:nullptr;
}
Language desktopLanguage(){
    for(auto key:{"LC_ALL","LC_MESSAGES","LANG"})
        if(auto* locale=environment(key))return clientLanguage(locale);
    return Language::English;
}
int waitFor(pid_t child){
    int status=0;
    pid_t id;
    do{id=waitpid(child,&status,0);}while(id<0&&errno==EINTR);
    if(id!=child)return -1;
    if(WIFSIGNALED(status))return 128+WTERMSIG(status);
    return WIFEXITED(status)?WEXITSTATUS(status):-1;
}
void stop(int) noexcept {
    static_assert(atomic_bool::is_always_lock_free);
    requestShutdown();
}
}
fs::path appDirectory(){
#ifndef __APPLE__
    if(auto* state=environment("XDG_STATE_HOME");state&&fs::path(state).is_absolute())
        return fs::path(state)/"FactoryCC";
#endif
    auto* home=environment("HOME");
    ensure(home&&fs::path(home).is_absolute(),tr("找不到用户目录","Home directory unavailable"));
#ifdef __APPLE__
    return fs::path(home)/"Library/Application Support/FactoryCC";
#else
    return fs::path(home)/".local/state/FactoryCC";
#endif
}
void desktopConsole(bool){}
bool terminalAttached(){
    auto term=environment("TERM");
    return isatty(STDIN_FILENO)&&isatty(STDOUT_FILENO)&&(!term||string_view(term)!="dumb");
}
void watchForShutdown(){
    struct sigaction action{};
    sigemptyset(&action.sa_mask);
    action.sa_handler=stop;
    if(sigaction(SIGINT,&action,nullptr)||sigaction(SIGTERM,&action,nullptr))
        throw system_error(errno,generic_category(),"sigaction");
}
namespace {
void launchDesktop(vector<string> values){
    vector<char*> args;
    for(auto& v:values)args.push_back(v.data());
    args.push_back(nullptr);
    posix_spawn_file_actions_t files;
    if(posix_spawn_file_actions_init(&files))return;
    posix_spawn_file_actions_addopen(&files,STDIN_FILENO,"/dev/null",O_RDONLY,0);
    posix_spawn_file_actions_addopen(&files,STDOUT_FILENO,"/dev/null",O_WRONLY,0);
    posix_spawn_file_actions_addopen(&files,STDERR_FILENO,"/dev/null",O_WRONLY,0);
    pid_t child{};
    int rc=posix_spawnp(&child,args[0],&files,nullptr,args.data(),environ);
    posix_spawn_file_actions_destroy(&files);
    if(!rc)thread([child]{waitFor(child);}).detach();
}
}
void openBrowser(const string& url){
#ifdef __APPLE__
    launchDesktop({"/usr/bin/open",url});
#else
    launchDesktop({"xdg-open",url});
#endif
}
void notifyDesktop(const string& message){
#ifdef __APPLE__
    launchDesktop({"/usr/bin/osascript","-e","on run argv\n display notification (item 1 of argv) with title \"FactoryCC\"\nend run",message});
#else
    launchDesktop({"notify-send","--app-name=FactoryCC","FactoryCC",message});
#endif
}
string systemCurl(){return "/usr/bin/curl";}
int runProcess(const vector<string>& args,stop_token cancel){
    auto values=args;
    vector<char*> argv;
    for(auto& arg:values)argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t child{};
    if(auto code=posix_spawnp(&child,argv[0],nullptr,nullptr,argv.data(),environ))
        throw system_error(code,generic_category(),tr("无法启动程序","Could not start the program"));
    if(cancel.stop_possible()){
        int status;
        while(!cancel.stop_requested()){
            auto done=waitpid(child,&status,WNOHANG);
            if(done==child)return WIFEXITED(status)?WEXITSTATUS(status):-1;
            if(done<0&&errno!=EINTR)return -1;
            this_thread::sleep_for(chrono::milliseconds(50));
        }
        kill(child,SIGTERM);
    }
    int result=waitFor(child);
    ensure(result>=0,tr("读取退出状态失败","Could not read the exit status"));
    return result;
}
void readyBanner(const ServerOptions& opts){
    cout<<"FactoryCC " FCC_VERSION " HTTP "<<opts.httpPort<<" UDP "<<opts.udpPort<<endl;
    if(opts.quiet)return;
    if(opts.httpPort)cout<<"http://127.0.0.1:"<<opts.httpPort<<"/\n";
    if(opts.udpPort)cout<<"udp://127.0.0.1:"<<opts.udpPort<<'\n';
    cout<<tr("按 Ctrl+C 退出。","Press Ctrl+C to quit.")<<endl;
}
}

int main(int argc,char** argv){
    fcc::LanguageScope locale(fcc::desktopLanguage());
    try{
#ifdef __APPLE__
        if(argc==1&&!fcc::terminalAttached())return fcc::menuApplication();
#endif
        return fcc::run(std::vector<std::string>(argv,argv+argc));
    }
    catch(const std::exception& e){std::cerr<<"FactoryCC: "<<e.what()<<std::endl;return 1;}
}
