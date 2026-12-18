#pragma once
#include <fcc/compiler.hpp>
#include <fcc/build.hpp>

namespace fcc {
J diagnostic(const string& peer,const string& operation,const string& stage,bool cuda,
             const exception& error,double ms,J context=J::object());
fs::path appDirectory();
int install(const fs::path& exe,const string& dll,bool silent);
class Jobs {
    struct State;
    unique_ptr<State> state;
public:
    explicit Jobs(Compiler backend);
    ~Jobs();
    bool cudaAvailable() const;
    J call(const string& peer,int player,const string& session,const string& request,const J& message);
};
struct ServerOptions {
    int httpPort=0,udpPort=0;
    bool quiet=false;
    vector<wstring> game;
};
int serve(Jobs& jobs,const ServerOptions& opts);
void readyBanner(const ServerOptions& opts,bool cuda);
} // namespace fcc
