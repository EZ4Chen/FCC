#include <fcc/language.hpp>
#include <fcc/factorio.hpp>
#include <fcc/platform/measurement.hpp>

namespace fcc {
// A measurement row describes one physical speed and power rating. Split
// the verified receivers by actual coverage, preserving every entity ID,
// assigned load, recipe and material boundary. The signed plan stays intact.
J measurementLayout(const Result& result){
    J layout=result.layout;
    if(!result.summary.contains("beacons"))return layout;
    auto& ir=layout.at("ir");
    auto& machines=layout.at("machines");
    auto& rows=ir.at("modules");
    map<string,const J*> coverage;
    set<string> names;
    map<string,const J*> sources;
    for(auto& row:rows){
        names.insert(str(row.at("id")));
        if(row.contains("beacon"))sources.emplace(str(row.at("id")),&row.at("beacon"));
    }
    for(auto& line:result.summary.at("beacons").at("lines"))
        coverage.emplace(str(line.at("line")),&line.at("coverage"));
    J installed=J::array();
    for(auto& row:rows){
        auto key=str(row.at("id"));
        if(!coverage.contains(key)){row.erase("exposure");installed.push_back(row);continue;}
        auto& groups=*coverage.at(key);
        if(groups.size()==1&&!groups.front().contains("sources")&&row.contains("beacon")&&
           groups.front().at("hits")==row.at("beacon").at("count")){
            row.erase("exposure");installed.push_back(row);continue;
        }
        int total=0;
        double work=0;
        for(auto& group:groups){
            auto hits=group.at("hits").get<int>();
            auto line=row;
            line.erase("exposure");
            if(total){
                auto id=key+"/beacon/"+to_string(hits);
                while(!names.insert(id).second)id+="/";
                line["id"]=id;
                if(ir.contains("reserves"))for(auto& rule:ir.at("reserves")){
                    auto& ids=rule.at("consumers");
                    if(ranges::find(ids,row.at("id"))!=ids.end())ids.push_back(id);
                }
            }
            line.erase("equipment");
            line["origin"]=key;
            if(group.contains("sources")){
                auto& samples=row.at("exposure");
                auto reading=ranges::find_if(samples,[&](const J& v){return v.at("sources")==group.at("sources");});
                ensure(reading!=samples.end(),fcc::tr("送测机组缺少组合实测数据 ","Missing measurements for tested machine group: ")+key);
                line["speed"]=reading->at("speed");
                line["watts"]=reading->at("watts");
                line.erase("beacon");
                for(auto& [origin,n]:group.at("sources").items()){
                    J b=*sources.at(origin);b.erase("profile");b["count"]=n;
                    if(group.at("sources").size()==1)line["beacon"]=move(b);
                    else line["beacon_effects"].push_back(move(b));
                }
            }else if(hits){
                auto& b=line.at("beacon");
                if(b.at("count")!=hits){
                    auto& profile=b.at("profile");
                    auto reading=ranges::find_if(profile,[&](const J& v){return v.at("count")==hits;});
                    ensure(reading!=profile.end(),fcc::tr("送测机组缺少实际覆盖读数 ","Missing actual beacon coverage for tested group: ")+key);
                    b["count"]=hits;
                    line["speed"]=reading->at("speed");line["watts"]=reading->at("watts");
                }
            }
            int n=0;
            double load=0;
            for(auto& entity:group.at("entities")){
                auto& m=machines.at(entity.get<size_t>()-1);
                ensure(m.at(0)==key,fcc::tr("送测机器与原工序不符 ","Tested machine differs from original step: ")+key);
                m[0]=line.at("id");m[1]=n++;
                load+=m.at(2).get<double>();
            }
            line["count"]=n;line["crafts"]=load;
            installed.push_back(move(line));
            total+=n;work+=load;
        }
        ensure(total==row.at("count")&&nearly(work,row.at("crafts")),fcc::tr("送测机组与原计划不符 ","Tested group differs from original plan: ")+key);
    }
    rows=move(installed);
    validate(ir);
    return layout;
}
// Only an explicitly configured, separate FactoryBench installation runs
// games. No request supplies an executable, command line or filesystem path.
J Evaluation::run(const Result& result,const Progress& progress,Clock::time_point deadline)const{
    ensure(available(),fcc::tr("未配置 FactoryBench","FactoryBench is not configured"));
    auto expired=[&]{
        return Issue(Outcome::Failed,"FB_TIMEOUT",fcc::tr("FactoryBench 验收超过 ","FactoryBench stopped after exceeding the time limit of ")+to_string(timeout.count())+fcc::tr(" 秒，已停止本次验收。"," seconds."),
                     {{"timeout_seconds",timeout.count()}});
    };
    ensure(!progress.stop.stop_requested(),fcc::tr("验收中止","Acceptance cancelled"));
    if(Clock::now()>=deadline)throw expired();
    auto folder=fs::temp_directory_path()/("factorycc-"+id());
    ensure(fs::create_directory(folder),fcc::tr("无法创建独立验收目录","Could not create an isolated test directory"));
    struct Temp{
        fs::path path;
        ~Temp(){
            error_code ec;
            for(auto f:{"request.json","case.json","case.txt","report.json"})fs::remove(path/f,ec);
            fs::remove(path,ec);
        }
    } temp{folder};
    saveFile(folder/"request.json",J{{"layout",measurementLayout(result)},{"design",result.design},
              {"metrics",result.metrics},{"code",result.code}}.dump());
    progress.stage(result.layout.at("startup").empty()?fcc::tr("FactoryBench 独立地图热启动 · 三个完整窗口","FactoryBench isolated map · warm start · three full windows"):
             fcc::tr("FactoryBench 独立地图冷启动 · 检查一次性投料与三个完整窗口","FactoryBench isolated map · cold start · check initial charge and three full windows"));
    const auto status=platform::runMeasurement(root,folder,progress.stop,deadline);
    if(!status)throw expired();
    ensure(fs::is_regular_file(folder/"report.json"),fcc::tr("FactoryBench 未提供验收报告","FactoryBench returned no acceptance report"));
    auto report=parse(readFile(folder/"report.json"));
    if(report.contains("error"))throw runtime_error(str(report.at("error")));
    ensure(*status==0,fcc::tr("FactoryBench 异常退出","FactoryBench exited unexpectedly"));
    return report;
}
}
