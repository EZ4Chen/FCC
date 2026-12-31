#pragma once
#include <fcc/compiler.hpp>
#include <fcc/build.hpp>
#include <atomic>
#include <stop_token>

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
inline constexpr array gameOperations={"prepare","compile","status","verify","blueprint","disconnect"};
inline J backendInfo(){
    auto info=buildInfo();
    info["api"]=FCC_API;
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
bool terminalAttached();
#ifdef _WIN32
bool launchedFromDesktop();
#endif
void openBrowser(const string& url);
void notifyDesktop(const string& message);
void setLogLevel(string_view level);
void logTiming(string_view peer,string_view operation,bool ok,double ms) noexcept;
void watchForShutdown();
void requestShutdown() noexcept;
int runProcess(const vector<string>& args,stop_token cancel={});
string systemCurl();
string pixelFont();
void exportFont(const fs::path& folder);
fs::path appDirectory();
struct Preferences {
    static constexpr int defaultPort=18433,gamePort=18434,defaultWeb=18432;
    int udp=defaultPort,http=defaultWeb,historyLimit=0,idleMinutes=0;
    int autoTrialLimit=0,eventLimit=0;
    bool animation=true,archive=true,openBrowser=true,notifications=true;
    bool autoUpdates=string_view(FCC_VERSION)==FCC_RELEASE;
    bool pixelWindow=true;
    string locale="auto",historyDir,logLevel="normal",theme="classic";
};
Preferences readPreferences();
void savePreferences(const Preferences& prefs);
void saveJson(const fs::path& path,const J& data);
fs::path historyPath(const Preferences& prefs,const fs::path& overridePath);
int nonnegativeNumber(const string& value);
int portNumber(const string& value);
struct LiveSearch {
    enum Phase { Reading, Searching, Reviewing, Delivering } phase=Reading;
    struct Minimum {int attempt,area;double ms;};
    SearchInfo info;
    int feasible=0;
    double searchStartMs=0;
    vector<Minimum> curve;
    shared_ptr<const SearchPreview> layout;
    bool verify=false;
};
struct Overview {
    enum Game { Waiting, Recent, Silent } game=Waiting;
    int64_t lastContactMs=0;
    string gameVersion,gameBuild,connection,task,stage,title,source,lastArchive,archiveError;
    int gameApi=0,gamePort=0,attempts=0,completed=0,batches=0;
    double elapsedMs=0;
    bool running=false,cancelling=false;
    uint64_t revision=0;
    vector<string> messages;
    LiveSearch live;
};
struct ServerOptions;
class Jobs {
    struct State;
    unique_ptr<State> state;
public:
    Jobs(Compiler backend,const ServerOptions& opts);
    ~Jobs();
    void stop();
    Overview overview()const;
    bool cancel(const string& task);
    void configure(const Preferences& settings);
    fs::path historyFolder()const;
    void interacted();
    bool idleExpired();
    J call(const string& peer,int player,const string& session,const string& request,const J& message);
};
struct ServerOptions {
    static constexpr int gamePort=Preferences::gamePort;
    int httpPort=0,udpPort=0;
    bool quiet=false,terminal=false,window=false,pixel=false;
    Preferences settings;
    fs::path historyOverride;
    vector<string> game;
};
struct TerminalWeb {
    function<bool()> running;
    function<void(int,const string&,bool)> open;
    function<void()> stop;
};
void runTerminal(Jobs& jobs,const ServerOptions& opts,const TerminalWeb& web,const atomic_bool& ending);
int serve(Jobs& jobs,const ServerOptions& opts);
void readyBanner(const ServerOptions& opts);
} // namespace fcc
