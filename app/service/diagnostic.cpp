#include <fcc/language.hpp>
#include "service.hpp"
#include <format>
#include <mutex>

namespace fcc {
namespace {
enum class Level {Errors,Normal,Verbose};
atomic<Level> logLevel{Level::Normal};
void appendLog(const string& file,const J& data){
    static mutex files;
    lock_guard lock(files);
    const auto folder=appDirectory()/"logs";
    fs::create_directories(folder);
    ofstream log(folder/file,ios::binary|ios::app);
    log<<data.dump(-1,' ',false,J::error_handler_t::replace)<<'\n';
}
}
void setLogLevel(string_view value){
    logLevel=value=="errors"?Level::Errors:value=="verbose"?Level::Verbose:Level::Normal;
}
void logTiming(string_view peer,string_view operation,bool ok,double ms) noexcept{
    if(logLevel.load()!=Level::Verbose)return;
    try{
        const auto now=chrono::floor<chrono::milliseconds>(chrono::system_clock::now());
        const chrono::year_month_day date{chrono::floor<chrono::days>(now)};
        appendLog(format("activity-{:04}-{:02}-{:02}.jsonl",int(date.year()),unsigned(date.month()),unsigned(date.day())),
            {{"utc_ms",now.time_since_epoch().count()},{"source",peer=="web"?"web":"mod"},
             {"operation",operation},{"ok",ok},{"elapsed_ms",ms}});
    }catch(const exception&){}
}
// Local events contain no session, document, blueprint or file name. Only
// the user-facing export attaches a reproducible copy of the input.
J diagnostic(const string& peer,const string& operation,const string& stage,bool cuda,
             const exception& error,double ms,J context){
    auto problem=dynamic_cast<const Issue*>(&error);
    auto syntax=dynamic_cast<const J::parse_error*>(&error);
    string text=error.what();
    if(syntax)text=fcc::localizedFormat("JSON 格式有误，请检查第 {} 字节附近的内容。","Invalid JSON. Check the content near byte {}.",syntax->byte);
    if(text.size()>2048){
        size_t end=2048;
        while(end&&(static_cast<unsigned char>(text[end])&0xc0)==0x80)--end;
        text.resize(end);
    }
    string code=problem?problem->code:syntax?"INVALID_JSON":operation+".failed";
    const auto now=chrono::floor<chrono::seconds>(chrono::system_clock::now());
    const auto midnight=chrono::floor<chrono::days>(now);
    const chrono::year_month_day date{midnight};
    const chrono::hh_mm_ss time{now-midnight};
    string day=format("{:04}-{:02}-{:02}",int(date.year()),unsigned(date.month()),unsigned(date.day()));
    J data={{"id","FCC-"+id().substr(0,12)},{"code",code},{"operation",operation},{"stage",stage},
            {"error",text},{"source",peer=="web"?"web":"mod"},{"backend",FCC_VERSION},
            {"compiler",backendInfo()},{"cuda_available",cuda},{"elapsed_ms",ms},
            {"utc",format("{}T{:02}:{:02}:{:02}Z",day,time.hours().count(),time.minutes().count(),time.seconds().count())}};
    auto outcome=problem?problem->outcome:Outcome::Failed;
    switch(outcome){
        case Outcome::Infeasible:
            data["outcome"]="infeasible";data["title"]=tr("当前条件下规划不可行","Plan infeasible under current constraints");break;
        case Outcome::Unsupported:
            data["outcome"]="unsupported";data["title"]=tr("暂不支持","Not yet supported");break;
        case Outcome::SearchExhausted:
            data["outcome"]="search_exhausted";data["title"]=tr("本次搜索未出解","Search inconclusive");break;
        case Outcome::Failed:
            data["outcome"]="failed";break;
    }
    if(problem&&!problem->details.empty())context["details"]=problem->details;
    if(!context.empty())data["context"]=move(context);
    // Reporting must not replace the original error on a read-only profile.
    if(outcome!=Outcome::Failed&&logLevel.load()==Level::Errors)return data;
    try{
        auto prefix=outcome==Outcome::Failed?"errors-":"diagnostics-";
        appendLog(prefix+day+".jsonl",data);
    }catch(const exception&){}
    return data;
}
}
