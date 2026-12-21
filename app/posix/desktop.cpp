#include "service.hpp"
#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdlib>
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
void watchForShutdown(){
    struct sigaction action{};
    sigemptyset(&action.sa_mask);
    action.sa_handler=stop;
    if(sigaction(SIGINT,&action,nullptr)||sigaction(SIGTERM,&action,nullptr))
        throw system_error(errno,generic_category(),"sigaction");
}
void openBrowser(const string& url){
#ifdef __APPLE__
    string command="/usr/bin/open";
#else
    string command="xdg-open";
#endif
    string target=url;
    char* argv[]{command.data(),target.data(),nullptr};
    pid_t child{};
    if(!posix_spawnp(&child,command.c_str(),nullptr,nullptr,argv,environ)){
        thread([child]{waitFor(child);}).detach();
    }
}
int launchGame(const vector<string>& args){
    auto values=args;
    vector<char*> argv;
    for(auto& arg:values)argv.push_back(arg.data());
    argv.push_back(nullptr);
    pid_t child{};
    if(auto code=posix_spawnp(&child,argv[0],nullptr,nullptr,argv.data(),environ))
        throw system_error(code,generic_category(),tr("游戏启动失败","Could not start Factorio"));
    int result=waitFor(child);
    ensure(result>=0,tr("读取游戏退出状态失败","Could not read the game's exit status"));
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
        if(argc==1)return fcc::menuApplication();
#endif
        return fcc::run(std::vector<std::string>(argv,argv+argc));
    }
    catch(const std::exception& e){std::cerr<<"FactoryCC: "<<e.what()<<std::endl;return 1;}
}
