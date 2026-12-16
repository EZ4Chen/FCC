#include <fcc/factorio.hpp>
#include <windows.h>

namespace fcc {
bool Evaluation::available()const{
    return !root.empty()&&fs::is_regular_file(root/L".venv/Scripts/python.exe")&&
           fs::is_regular_file(root/L"FactoryCC/tools/measure_closed.py")&&
           fs::is_regular_file(root/L"FactoryBench/evaluator/blueprint.py");
}
// Only an explicitly configured, separate FactoryBench installation runs
// games. No request supplies an executable, command line or filesystem path.
J Evaluation::run(const Result& result,const Progress& progress,Clock::time_point deadline)const{
    ensure(available(),"未配置 FactoryBench");
    auto expired=[&]{
        return Issue("FB_TIMEOUT","FactoryBench 验收超过 "+to_string(timeout.count())+" 秒，已停止本次验收。",
                     {{"timeout_seconds",timeout.count()}});
    };
    ensure(!progress.stop.stop_requested(),"验收中止");
    if(Clock::now()>=deadline)throw expired();
    auto folder=fs::temp_directory_path()/("factorycc-"+id());
    ensure(fs::create_directory(folder),"无法创建独立验收目录");
    struct Temp{
        fs::path path;
        ~Temp(){
            error_code ec;
            for(auto f:{"request.json","case.json","case.txt","report.json"})fs::remove(path/f,ec);
            fs::remove(path,ec);
        }
    } temp{folder};
    saveFile(folder/"request.json",J{{"layout",result.layout},{"design",result.design},
              {"metrics",result.metrics},{"code",result.code}}.dump());
    auto python=root/L".venv/Scripts/python.exe";
    wstring cmd=L"python.exe -X utf8 -B -m FactoryCC tool measure_closed \""+folder.wstring()+L"\"";
    progress.stage(result.layout.at("startup").empty()?"FactoryBench 独立地图热启动 · 三个完整窗口":
             "FactoryBench 独立地图冷启动 · 检查一次性投料与三个完整窗口");
    // Only the evaluation subprocess tree belongs to this job. The player's
    // game and any separately started companion are never assigned to it.
    struct Handle{
        HANDLE h;
        ~Handle(){if(h)CloseHandle(h);}
    } group{CreateJobObjectW(nullptr,nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy{};
    policy.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!group.h||!SetInformationJobObject(group.h,JobObjectExtendedLimitInformation,&policy,sizeof(policy)))
        throw runtime_error("无法建立独立的 FactoryBench 验收进程组");
    STARTUPINFOW info{};info.cb=sizeof(info);
    PROCESS_INFORMATION child{};
    ensure(CreateProcessW(python.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,
           nullptr,root.c_str(),&info,&child)!=FALSE,"无法启动 FactoryBench");
    Handle process{child.hProcess},thread{child.hThread};
    if(!AssignProcessToJobObject(group.h,process.h)){
        TerminateProcess(process.h,1);
        throw runtime_error("无法管理 FactoryBench 验收进程");
    }
    ensure(ResumeThread(thread.h)!=DWORD(-1),"无法运行 FactoryBench");
    stop_callback cancel(progress.stop,[&]{TerminateJobObject(group.h,1);});
    auto left=chrono::ceil<chrono::milliseconds>(deadline-Clock::now()).count();
    auto wait=left>0?WaitForSingleObject(process.h,DWORD(left)):WAIT_TIMEOUT;
    if(wait==WAIT_TIMEOUT){
        ensure(TerminateJobObject(group.h,1)&&WaitForSingleObject(process.h,3000)==WAIT_OBJECT_0,
               "FactoryBench 验收超时，未能确认验收进程已退出");
        throw expired();
    }
    ensure(wait==WAIT_OBJECT_0&&!progress.stop.stop_requested(),"验收中止");
    DWORD status=0;
    ensure(GetExitCodeProcess(process.h,&status)!=FALSE,"无法读取 FactoryBench 退出状态");
    ensure(fs::is_regular_file(folder/"report.json"),"FactoryBench 未提供验收报告");
    auto report=parse(readFile(folder/"report.json"));
    if(report.contains("error"))throw runtime_error(str(report.at("error")));
    ensure(status==0,"FactoryBench 异常退出");
    return report;
}
}
