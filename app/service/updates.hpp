#pragma once
#include "service.hpp"
#include <thread>

namespace fcc {
struct Release {
    string version;
    bool package=false;
    bool newer()const;
    string url(bool download)const;
};
Release readRelease(const J& doc);
class Updates {
    int64_t checked=0;
    string ignored;
    Release newest,reply;
    bool started=false,manual=false;
    atomic_bool finished=false;
    jthread task;
    void save()const;
public:
    Updates();
    bool start(bool explicitRequest);
    bool active()const{return started;}
    bool ready()const{return finished.load();}
    // Only manual checks produce status messages.
    string collect();
    const Release& available()const{return newest;}
    bool visible()const{return newest.newer()&&newest.version!=ignored;}
    void ignore();
};
} // namespace fcc
