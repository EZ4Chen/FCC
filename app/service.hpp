#pragma once
#include <fcc/compiler.hpp>
#include <fcc/build.hpp>

namespace fcc {
// Deployment details are useful for diagnostics. They must not be written
// into the portable design identity or used as the client matching key.
#if defined(__arm64__) || defined(__aarch64__)
inline constexpr auto architecture="arm64";
#elif defined(__x86_64__) || defined(_M_X64)
inline constexpr auto architecture="x86_64";
#else
#error Unsupported FactoryCC architecture
#endif
inline J backendInfo(){
    auto info=buildInfo();
    info["platform"]=FCC_PLATFORM;
    info["architecture"]=architecture;
#ifdef FCC_CUDA
    info["cuda_compiled"]=true;
#else
    info["cuda_compiled"]=false;
#endif
    return info;
}
J diagnostic(const string& peer,const string& operation,const string& stage,bool cuda,
             const exception& error,double ms,J context=J::object());
int run(const vector<string>& args);
void desktopConsole(bool open);
void openBrowser(const string& url);
void watchForShutdown();
void requestShutdown() noexcept;
int launchGame(const vector<string>& args);
fs::path appDirectory();
class Jobs {
    struct State;
    unique_ptr<State> state;
public:
    explicit Jobs(Compiler backend);
    ~Jobs();
    void stop();
    J call(const string& peer,int player,const string& session,const string& request,const J& message);
};
struct ServerOptions {
    static constexpr int modPort=18433,gamePort=18434;
    int httpPort=0,udpPort=0;
    bool quiet=false;
    vector<string> game;
};
int serve(Jobs& jobs,const ServerOptions& opts);
void readyBanner(const ServerOptions& opts);
} // namespace fcc
