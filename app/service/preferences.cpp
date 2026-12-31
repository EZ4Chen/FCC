#include "service.hpp"

namespace fcc {
namespace {
fs::path file(){return appDirectory()/"terminal.json";}
void validatePrefs(const Preferences& p){
    ensure(p.udp>0&&p.udp<=65535&&p.http>0&&p.http<=65535,tr("端口应在 1 到 65535 之间","Ports must be in 1–65535"));
    ensure(one(p.locale,{"auto","zh","en"}),tr("无效的终端语言","Invalid terminal language"));
    ensure(one(p.theme,{"classic","amber","green"}),tr("无效的配色主题","Invalid color theme"));
    ensure(one(p.logLevel,{"errors","normal","verbose"}),tr("无效的日志级别","Invalid log level"));
    ensure((!p.autoTrialLimit||p.autoTrialLimit>=8)&&p.eventLimit>=0,
           tr("自动试排上限请填 0 或至少 8，事件上限须非负","Use 0 or at least 8 trials and a non-negative event limit"));
    ensure(p.idleMinutes>=0&&p.historyLimit>=0,tr("数量和分钟数不能为负数","Counts and minutes cannot be negative"));
    ensure(p.historyDir.find_first_of("\r\n\0",0,3)==string::npos,tr("无效的历史目录","Invalid history directory"));
}
}
int nonnegativeNumber(const string& value){
    int n=0;
    const auto end=value.data()+value.size();
    auto [next,error]=from_chars(value.data(),end,n);
    ensure(error==errc{}&&next==end&&n>=0,tr("请填写非负整数，0 表示关闭限制。","Enter a non-negative integer. Use 0 for no limit."));
    return n;
}
fs::path historyPath(const Preferences& p,const fs::path& overridePath){
    if(!overridePath.empty())return fs::absolute(overridePath).lexically_normal();
    if(!p.historyDir.empty())return fs::absolute(fs::path(u8string(p.historyDir.begin(),p.historyDir.end()))).lexically_normal();
    // The extraction directory changes on upgrades. Follow the same per-user
    // root as terminal.json regardless of launcher or working directory.
    return appDirectory()/"FCC-history";
}
Preferences readPreferences(){
    Preferences p;
    const auto path=file();
    if(!fs::exists(path))return p;
    try{
        auto data=parse(readFile(path));
        ensure(!data.contains("schema")||data.at("schema")=="factorycc.terminal.v1",
            tr("不支持此设置文件版本，文件未改动。","Unsupported settings version. The file was left unchanged."));
        p.udp=portNumber(data.at("udp").dump());
        p.http=portNumber(data.at("http").dump());
        p.animation=data.at("animation").get<bool>();
        p.archive=data.at("archive").get<bool>();
        p.locale=str(data.at("locale"));
        p.historyDir=data.value("history_dir",p.historyDir);
        if(data.contains("history_limit"))p.historyLimit=nonnegativeNumber(data.at("history_limit").dump());
        if(data.contains("auto_trial_limit"))p.autoTrialLimit=nonnegativeNumber(data.at("auto_trial_limit").dump());
        if(data.contains("event_limit"))p.eventLimit=nonnegativeNumber(data.at("event_limit").dump());
        if(data.contains("idle_minutes"))p.idleMinutes=nonnegativeNumber(data.at("idle_minutes").dump());
        p.openBrowser=data.value("open_browser",p.openBrowser);
        p.notifications=data.value("notifications",p.notifications);
        p.autoUpdates=data.value("auto_updates",p.autoUpdates);
        p.pixelWindow=data.value("pixel_window",p.pixelWindow);
        p.logLevel=data.value("log_level",p.logLevel);
        p.theme=data.value("theme",p.theme);
        validatePrefs(p);
    }catch(const exception& e){
        throw runtime_error(string(tr("请检查 FactoryCC/terminal.json，","Check FactoryCC/terminal.json, "))+e.what());
    }
    return p;
}
void saveJson(const fs::path& path,const J& data){
    const auto tmp=path.parent_path()/("settings-"+id()+".tmp");
    fs::create_directories(path.parent_path());
    try{
        saveFile(tmp,data.dump(2));
        fs::rename(tmp,path);
    }catch(...){
        error_code ignored;
        fs::remove(tmp,ignored);
        throw;
    }
}
void savePreferences(const Preferences& p){
    validatePrefs(p);
    saveJson(file(),J{{"schema","factorycc.terminal.v1"},{"udp",p.udp},{"http",p.http},{"archive",p.archive},{"animation",p.animation},{"locale",p.locale},
        {"history_dir",p.historyDir},{"history_limit",p.historyLimit},{"open_browser",p.openBrowser},
        {"auto_trial_limit",p.autoTrialLimit},{"event_limit",p.eventLimit},
        {"notifications",p.notifications},{"idle_minutes",p.idleMinutes},{"log_level",p.logLevel},{"theme",p.theme},
        {"auto_updates",p.autoUpdates},{"pixel_window",p.pixelWindow}});
}
} // namespace fcc
