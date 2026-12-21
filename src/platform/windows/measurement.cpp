#include <fcc/factorio.hpp>
#include <fcc/platform/measurement.hpp>
#include <windows.h>

namespace fcc {
bool Evaluation::available()const{
    return !root.empty()&&fs::is_regular_file(root/L".venv/Scripts/python.exe")&&
           fs::is_regular_file(root/L"FactoryCC/tools/measure_closed.py")&&
           fs::is_regular_file(root/L"FactoryBench/evaluator/blueprint.py");
}
optional<int> platform::runMeasurement(const fs::path& root,const fs::path& folder,
                                      stop_token stop,Clock::time_point deadline){
    auto python=root/L".venv/Scripts/python.exe";
    wstring cmd=L"python.exe -X utf8 -B -m FactoryCC tool measure_closed \""+folder.wstring()+L"\"";
    // Only the evaluation subprocess tree belongs to this job. The player's
    // game and any separately started companion are never assigned to it.
    struct Handle{
        HANDLE h;
        ~Handle(){if(h)CloseHandle(h);}
    } group{CreateJobObjectW(nullptr,nullptr)};
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION policy{};
    policy.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!group.h||!SetInformationJobObject(group.h,JobObjectExtendedLimitInformation,&policy,sizeof(policy)))
        throw runtime_error(fcc::tr("无法建立独立的 FactoryBench 验收进程组","Could not create an isolated FactoryBench process group"));
    STARTUPINFOW info{};info.cb=sizeof(info);
    PROCESS_INFORMATION child{};
    ensure(CreateProcessW(python.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,
           nullptr,root.c_str(),&info,&child)!=FALSE,fcc::tr("无法启动 FactoryBench","Could not start FactoryBench"));
    Handle process{child.hProcess},thread{child.hThread};
    if(!AssignProcessToJobObject(group.h,process.h)){
        TerminateProcess(process.h,1);
        throw runtime_error(fcc::tr("无法管理 FactoryBench 验收进程","Could not manage the FactoryBench process"));
    }
    ensure(ResumeThread(thread.h)!=DWORD(-1),fcc::tr("无法运行 FactoryBench","Could not run FactoryBench"));
    stop_callback cancel(stop,[&]{TerminateJobObject(group.h,1);});
    auto left=chrono::ceil<chrono::milliseconds>(deadline-Clock::now()).count();
    auto wait=left>0?WaitForSingleObject(process.h,DWORD(left)):WAIT_TIMEOUT;
    if(wait==WAIT_TIMEOUT){
        ensure(TerminateJobObject(group.h,1)&&WaitForSingleObject(process.h,3000)==WAIT_OBJECT_0,
               fcc::tr("FactoryBench 验收超时，未能确认验收进程已退出","FactoryBench timed out. Could not confirm that the test process exited"));
        return nullopt;
    }
    ensure(wait==WAIT_OBJECT_0&&!stop.stop_requested(),fcc::tr("验收中止","Acceptance cancelled"));
    DWORD status=0;
    ensure(GetExitCodeProcess(process.h,&status)!=FALSE,fcc::tr("无法读取 FactoryBench 退出状态","Could not read FactoryBench exit status"));
    return int(status);
}
}
