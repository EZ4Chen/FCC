#include "updates.hpp"
#include "version.hpp"

namespace fcc {
namespace {
int64_t now(){
    return chrono::duration_cast<chrono::seconds>(chrono::system_clock::now().time_since_epoch()).count();
}
fs::path cache(){return appDirectory()/"updates.json";}
string packageName(const string& version){
    return "FactoryCC-Backend-"+version+"-" FCC_TARGET+(string_view(FCC_PLATFORM)=="linux"?".tar.gz":".zip");
}
Release fetchRelease(stop_token stop){
    // The system client uses its own TLS trust store. Never invoke a shell,
    // follow a redirect, load a user curl config or send game / profile data.
    auto curl=systemCurl();
    if(curl.empty()||stop.stop_requested())return {};
    auto root=appDirectory();
    fs::create_directories(root);
    struct Temporary {
        fs::path path;
        ~Temporary(){error_code ec;fs::remove(path,ec);}
    } out{root/("release-"+id()+".tmp")};
    auto file=out.path.u8string();
    int code=runProcess({curl,"--disable","--fail","--silent","--proto","=https","--connect-timeout","3",
        "--max-time","6","--max-filesize","524288","--user-agent","FactoryCC","--header",
        "Accept: application/vnd.github+json","--output",string(file.begin(),file.end()),
        "https://api.github.com/repos/EZ4Chen/FCC/releases/latest"},stop);
    if(code||stop.stop_requested()||fs::file_size(out.path)>524288)return {};
    return readRelease(parse(readFile(out.path)));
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

Updates::Updates(){
    try{
        auto path=cache();
        if(!fs::is_regular_file(path)||fs::file_size(path)>4096)return;
        auto data=parse(readFile(path));
        auto version=data.value("latest","");
        if(parseRelease(version))
            newest={version,data.value("asset","")==packageName(version)};
        ignored=data.value("ignored","");
        checked=data.value("checked",int64_t(0));
    }catch(const exception&){} // The update cache is optional.
}
void Updates::save()const{
    saveJson(cache(),J{{"latest",newest.version},{"asset",newest.package?packageName(newest.version):""},
                         {"ignored",ignored},{"checked",checked}});
}
bool Updates::start(bool explicitRequest){
    if(started)return false;
    int64_t stamp=now();
    if(!explicitRequest&&checked>0&&stamp>=checked&&stamp-checked<86400)return false;
    manual=explicitRequest;
    checked=stamp;
    // Count attempts even when offline. A slow endpoint never blocks the UI.
    try{save();}catch(const exception&){if(!manual)return false;}
    reply={};
    task=jthread([this](stop_token stop){
        try{reply=fetchRelease(stop);}catch(const exception&){}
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
    if(reply.version.empty())
        return manual?tr("暂时无法检查更新，请检查网络和系统 curl。","Update check failed. Check your network and system curl."):"";
    newest=move(reply);
    if(manual&&ignored==newest.version)ignored.clear();
    try{save();}catch(const exception&){}
    if(!manual)return {};
    return string(tr("最新正式版 ","Latest release "))+newest.version+
        (newest.newer()?tr("，可在总览查看。"," · See Overview."):tr("，当前已无更高版本。"," · No newer release."));
}
void Updates::ignore(){
    auto before=ignored;
    ignored=newest.version;
    try{save();}catch(...){ignored=move(before);throw;}
}
} // namespace fcc
