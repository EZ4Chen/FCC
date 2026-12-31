#include "updates.hpp"
#include "version.hpp"

namespace fcc {
namespace {
int64_t now(){
    return chrono::duration_cast<chrono::seconds>(chrono::system_clock::now().time_since_epoch()).count();
}
fs::path cache(){return appDirectory()/"updates.json";}
string packageName(const string& version){
    return "FactoryCC-Backend-"+version+"-" FCC_PACKAGE_SUFFIX;
}
J fetch(const string& url,stop_token stop,bool* rateLimited=nullptr){
    // The system client uses its own TLS trust store. Never invoke a shell,
    // follow a redirect, load a user curl config or send game / profile data.
    auto curl=systemCurl();
    if(curl.empty()||stop.stop_requested())return {};
    auto root=appDirectory();
    fs::create_directories(root);
    struct Temporary {
        fs::path path;
        ~Temporary(){error_code ec;fs::remove(path,ec);}
    } out{root/("release-"+id()+".tmp")},headers{root/("headers-"+id()+".tmp")};
    auto file=out.path.u8string();
    vector<string> args{curl,"--disable","--fail","--silent","--proto","=https","--connect-timeout","3",
        "--max-time","6","--max-filesize","524288","--user-agent","FactoryCC","--header",
        "Accept: application/json","--output",string(file.begin(),file.end())};
    if(rateLimited){
        auto path=headers.path.u8string();
        args.insert(args.end(),{"--dump-header",string(path.begin(),path.end())});
    }
    args.push_back(url);
    int code=runProcess(args,stop);
    if(rateLimited&&code&&fs::is_regular_file(headers.path)&&fs::file_size(headers.path)<=65536){
        // curl exit codes vary by platform. Use the final HTTP response and quota.
        auto h=readFile(headers.path);
        for(char& c:h)if(c>='A'&&c<='Z')c=char(c-'A'+'a');
        auto last=h.rfind("\nhttp/");
        string_view response=string_view(h).substr(last==string::npos?0:last+1);
        auto status=response.substr(0,response.find('\r'));
        *rateLimited=status.starts_with("http/")&&
            (status.find(" 429")!=string_view::npos||
             (status.find(" 403")!=string_view::npos&&response.find("\nx-ratelimit-remaining: 0\r\n")!=string_view::npos));
    }
    if(code||stop.stop_requested()||fs::file_size(out.path)>524288)return {};
    return parse(readFile(out.path));
}
string_view installedMod(string_view build){
    return validBuild(build)?build.substr(0,build.find('-')):string_view{};
}
}
bool Release::newer()const{
    const auto v=parseRelease(version),current=parseRelease(FCC_RELEASE);
    return v&&current&&*v>*current;
}
string Release::url(bool download)const{
    if(!parseRelease(version))return {};
    string root="https://github.com/EZ4Chen/FCC/releases/";
    return download&&package?root+"download/v"+version+"/"+packageName(version):root+"tag/v"+version;
}
Release readRelease(const J& doc){
    if(!doc.is_object()||doc.value("draft",true)||doc.value("prerelease",true))return {};
    auto tag=doc.value("tag_name","");
    if(!tag.starts_with('v')||!parseRelease(string_view(tag).substr(1)))return {};
    Release release{tag.substr(1)};
    // Derive the URL locally from a validated version and our own target.
    // Remote text and URLs never become commands, markup or local paths.
    auto name=packageName(release.version);
    if(doc.contains("assets")&&doc.at("assets").is_array())
        for(const auto& asset:doc.at("assets"))
            if(asset.is_object()&&asset.value("name","")==name&&asset.value("state","")=="uploaded")
                release.package=true;
    return release;
}
string readModRelease(const J& doc){
    if(!doc.is_object()||doc.value("name","")!="factorycc"||
       !doc.contains("releases")||!doc.at("releases").is_array())return {};
    string best;
    for(const auto& entry:doc.at("releases")){
        if(!entry.is_object()||!entry.contains("info_json"))continue;
        const auto& info=entry.at("info_json");
        if(!info.is_object()||info.value("factorio_version","")!=FCC_GAME_VERSION)continue;
        auto version=entry.value("version","");
        if(parseRelease(version)>parseRelease(best))best=version;
    }
    return best;
}

Updates::Updates(){
    try{
        auto path=cache();
        if(!fs::is_regular_file(path)||fs::file_size(path)>4096)return;
        auto data=parse(readFile(path));
        auto version=data.value("latest","");
        if(parseRelease(version))
            newest={version,data.value("asset","")==packageName(version)};
        newest.rateLimited=data.value("rate_limited",false);
        ignored=data.value("ignored","");
        ignoredMod=data.value("ignored_mod","");
        auto mod=data.value("mod","");
        if(parseRelease(mod))modLatest=mod;
        auto stamp=data.value("checked",int64_t(0));
        if(stamp>0&&stamp<=now())checked=stamp;
        completed=data.value("completed",false);
    }catch(const exception&){} // The update cache is optional.
}
void Updates::save()const{
    saveJson(cache(),J{{"latest",newest.version},{"asset",newest.package?packageName(newest.version):""},
                         {"ignored",ignored},{"checked",checked},{"completed",completed},
                         {"mod",modLatest},{"ignored_mod",ignoredMod},{"rate_limited",newest.rateLimited}});
}
bool Updates::start(bool explicitRequest){
    if(started)return false;
    int64_t stamp=now();
    if(!explicitRequest&&checked>0&&stamp>=checked&&stamp-checked<86400)return false;
    manual=explicitRequest;
    checked=stamp;
    completed=false;
    // Count attempts even when offline. A slow endpoint never blocks the UI.
    try{save();}catch(const exception&){if(!manual)return false;}
    reply={};
    modReply.clear();
    task=jthread([this](stop_token stop){
        // The two sites publish independently. A failure on one must not hide the other.
        try{
            auto doc=fetch("https://api.github.com/repos/EZ4Chen/FCC/releases/latest",stop,&reply.rateLimited);
            if(!reply.rateLimited)reply=readRelease(doc);
        }
        catch(const exception&){}
        try{modReply=readModRelease(fetch("https://mods.factorio.com/api/mods/factorycc",stop));}
        catch(const exception&){}
        finished=true;
    });
    started=true;
    return true;
}
string Updates::collect(){
    if(!finished)return {};
    task.join();
    finished=false;
    started=false;
    completed=true;
    newest=move(reply);
    modLatest=move(modReply);
    if(manual&&ignored==newest.version)ignored.clear();
    if(manual&&ignoredMod==modLatest)ignoredMod.clear();
    try{save();}catch(const exception&){}
    if(!manual)return {};
    if(newest.rateLimited)return backendStatus();
    if(newest.version.empty()&&modLatest.empty())
        return tr("检查失败，请检查网络和系统 curl。","Update check failed. Check your network and system curl.");
    if(newest.version.empty())return tr("GitHub 检查失败，已获取 Mod 版本。","GitHub check failed. Mod version retrieved.");
    if(modLatest.empty())return tr("已获取后端版本，模组站检查失败。","Backend version retrieved. Mod Portal check failed.");
    return tr("检查完成，版本信息见设置。","Check complete. See Settings for versions.");
}
string Updates::backendStatus()const{
    if(!checked)return tr("尚未检查","Not checked yet");
    if(started)return tr("检查中…","Checking…");
    if(!completed)return tr("无检查结果","No result recorded");
    if(newest.rateLimited)return tr("GitHub 请求已限流，请稍后重试","GitHub rate limit reached. Try again later.");
    if(newest.version.empty())return tr("GitHub 检查失败","GitHub check failed");
    if(newest.newer())return string(tr("可更新至 ","Update to "))+newest.version;
    return string(tr("最新正式版 ","Latest release "))+newest.version+tr("，无需更新"," · No update needed");
}
string Updates::modStatus(string_view build)const{
    if(!completed)return backendStatus();
    if(modLatest.empty())return tr("模组站检查失败","Mod Portal check failed");
    auto local=installedMod(build);
    if(local.empty())return string(tr("模组站 ","Portal "))+modLatest+tr("，连接游戏后核对"," · Connect Factorio to compare");
    if(parseRelease(modLatest)>parseRelease(local))
        return string(local)+" → "+modLatest+tr("，请在游戏中更新"," · Update in Factorio");
    return string(local)+tr("，无需更新"," · No update needed");
}
bool Updates::modVisible(string_view build)const{
    auto local=installedMod(build);
    return !local.empty()&&modLatest!=ignoredMod&&parseRelease(modLatest)>parseRelease(local);
}
void Updates::ignore(string_view build){
    auto before=ignored,beforeMod=ignoredMod;
    if(visible())ignored=newest.version;
    if(modVisible(build))ignoredMod=modLatest;
    try{save();}catch(...){ignored=move(before);ignoredMod=move(beforeMod);throw;}
}
} // namespace fcc
