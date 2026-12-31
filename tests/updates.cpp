#include "service/updates.hpp"
#include <iostream>

// Exercise the same worker, file cache and status strings as the terminal.
// Only the profile directory and the two public HTTP replies are isolated.
namespace fcc {
namespace {
fs::path folder;
J github,portal;
string errorHeaders;
string check(Updates& updates,bool manual){
    ensure(updates.start(manual),"check did not start");
    ensure(!updates.start(true),"duplicate check");
    while(!updates.ready())this_thread::sleep_for(chrono::milliseconds(1));
    return updates.collect();
}
}
fs::path appDirectory(){return folder;}
void saveJson(const fs::path& path,const J& doc){saveFile(path,doc.dump());}
string systemCurl(){return "test-client";}
int runProcess(const vector<string>& args,stop_token){
    auto out=find(args.begin(),args.end(),"--output");
    if(out==args.end()||out+1==args.end())return 1;
    auto& url=args.back();
    const J* body=url=="https://api.github.com/repos/EZ4Chen/FCC/releases/latest"?&github:
                  url=="https://mods.factorio.com/api/mods/factorycc"?&portal:nullptr;
    if(body==&github&&!errorHeaders.empty()){
        auto header=find(args.begin(),args.end(),"--dump-header");
        if(header==args.end()||header+1==args.end())return 1;
        const auto& path=*(header+1);
        saveFile(fs::path(u8string(path.begin(),path.end())),errorHeaders);
        return errorHeaders.starts_with("HTTP/2")?56:22;
    }
    if(!body||body->is_null())return 1;
    const auto& file=*(out+1);
    saveFile(fs::path(u8string(file.begin(),file.end())),body->dump());
    return 0;
}
}

int main(){
    using namespace fcc;
    folder=fs::temp_directory_path()/("fcc-updates-"+id());
    fs::create_directory(folder);
    struct Cleanup {
        ~Cleanup(){error_code ec;fs::remove(folder/"updates.json",ec);fs::remove(folder,ec);}
    } cleanup;
    try{
        LanguageScope english(Language::English);
        Updates u;
        ensure(!u.lastCheck()&&u.backendStatus()=="Not checked yet","initial status");
        ensure(Preferences{}.autoUpdates==(string_view(FCC_VERSION)==FCC_RELEASE),"release default");
        const string build="1.9.0-0123456789abcdef";
        string asset="FactoryCC-Backend-99.0.0-" FCC_PACKAGE_SUFFIX;
        ensure(asset.ends_with(string_view(FCC_PLATFORM)=="windows"?".zip":".sh"),"package format");
        github=J{{"tag_name","v99.0.0"},{"draft",false},{"prerelease",false},
                 {"assets",J::array({J{{"name",asset},{"state","uploaded"},{"browser_download_url","https://invalid/"}}})}};
        portal=J{{"name","factorycc"},{"releases",J::array()}};
        for(auto v:{"1.10.0","1.9.1","bad"})
            portal["releases"].push_back(J{{"version",v},{"info_json",{{"factorio_version",FCC_GAME_VERSION}}}});
        portal["releases"].push_back(J{{"version","2.0.0"},{"info_json",{{"factorio_version","other"}}}});
        ensure(check(u,false).empty()&&u.visible()&&u.modVisible(build),"independent update checks");
        ensure(u.available().url(true)=="https://github.com/EZ4Chen/FCC/releases/download/v99.0.0/"+asset,
               "wrong platform download");
        ensure(!u.modVisible("")&&!u.modVisible("1.10.0-fedcba9876543210")&&
               u.modStatus("").find("Connect")!=string::npos,"unknown or equal mod");
        {
            LanguageScope chinese(Language::Chinese);
            ensure(u.backendStatus()=="可更新至 99.0.0"&&u.modStatus(build).find("请在游戏中更新")!=string::npos,"Chinese");
        }
        u.ignore(build);
        Updates saved;
        ensure(saved.lastCheck()==u.lastCheck()&&saved.lastCheck()>0&&!saved.start(false)&&
               !saved.visible()&&!saved.modVisible(build)&&saved.available().package,"cache and daily limit");
        ensure(!check(saved,true).empty()&&saved.visible()&&saved.modVisible(build),"manual recheck");
        github["assets"][0]["name"]=asset+".sha256";
        auto published=move(portal);
        portal=nullptr;
        check(saved,true);
        ensure(saved.visible()&&!saved.available().package&&saved.modStatus(build)=="Mod Portal check failed","missing asset");
        portal=move(published);
        github=nullptr;
        check(saved,true);
        ensure(!saved.visible()&&saved.modVisible(build)&&saved.backendStatus()=="GitHub check failed","mod only");
        portal=nullptr;
        check(saved,true);
        Updates offline;
        ensure(!offline.start(false)&&offline.backendStatus()=="GitHub check failed"&&
               offline.modStatus(build)=="Mod Portal check failed","failed attempt not persisted");
        errorHeaders="HTTP/2 403\r\nx-ratelimit-remaining: 4\r\n\r\n";
        check(offline,true);
        ensure(!offline.available().rateLimited,"misclassified access error");
        for(auto status:{"HTTP/1.1 403 Forbidden","HTTP/2 403"}){
            errorHeaders=string(status)+"\r\nX-RateLimit-Remaining: 0\r\n\r\n";
            check(offline,true);
            ensure(Updates{}.backendStatus().find("rate limit")!=string::npos,"rate limit lost");
        }
    }catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
}
