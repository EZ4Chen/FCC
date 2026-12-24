#include "history.hpp"
#include <fcc/build.hpp>

namespace fcc {
namespace {
bool recordId(string_view key){
    return key.size()==32&&key.find_first_not_of("0123456789abcdef")==string_view::npos;
}
J fields(const J& object,initializer_list<const char*> keys){
    J result=J::object();
    for(auto key:keys)
        if(auto i=object.find(key);i!=object.end())result[key]=*i;
    return result;
}
string readPart(const fs::path& file,size_t limit=maxBytes){
    ensure(fs::is_regular_file(fs::symlink_status(file))&&fs::file_size(file)<=limit,
           tr("历史文件缺失或过大","Missing or oversized history file"));
    return readFile(file);
}
J metadata(const fs::path& dir,const string& key){
    ensure(recordId(key)&&fs::is_directory(fs::symlink_status(dir)),tr("未找到历史蓝图","Blueprint history entry not found"));
    auto info=parse(readPart(dir/"record.json",128*1024));
    ensure(info.at("schema")=="factorycc.history.v1"&&info.at("id")==key&&info.at("title").is_string()
        &&info.at("created_ms").is_number_unsigned()&&info.at("created_ms")<253402300800000LL
        &&info.at("products").is_array()&&ranges::all_of(info.at("products"),[](const J& p){return p.is_string();})
        &&info.at("machines").is_number_unsigned()&&info.at("width").is_number_unsigned()
        &&info.at("height").is_number_unsigned()&&info.at("steps").is_number_unsigned()
        &&(!info.contains("compile_ms")||(info.at("compile_ms").is_number()&&info.at("compile_ms")>=0))
        &&info.at("version").is_string()&&one(str(info.at("source")),{"game","web"})
        &&one(str(info.at("mode")),{"static","warm","cold"}),
        tr("无效的历史记录","Invalid history record"));
    return info;
}
}

// Keep a name even when the planner supplies only rich-text icons or its
// generic export label. Product IDs remain searchable in either language.
string historyTitle(const J& plan){
    string title=plan.value("name","");
    for(size_t at=0;(at=title.find('[',at))!=string::npos;){
        auto end=title.find(']',at);
        if(end==string::npos)break;
        auto tag=title.substr(at+1,end-at-1);
        if(tag.starts_with("img=")||tag.starts_with("item=")||tag.starts_with("fluid=")||tag.starts_with("recipe="))
            title.erase(at,end-at+1);
        else at=end+1;
    }
    if(auto start=title.find_first_not_of(" \t\r\n");start!=string::npos&&title!="Planner snapshot")
        return title.substr(start,title.find_last_not_of(" \t\r\n")-start+1);
    for(auto k:{"targets","objectives"})if(plan.contains(k))
        for(auto& [name,value]:plan.at(k).items())
            if(!plan.contains("surplus")||!plan.at("surplus").contains(name)||value>plan.at("surplus").at(name))return name;
    return tr("生产线","Production line");
}

HistoryDraft::~HistoryDraft(){
    if(staging.empty())return;
    error_code ignored;
    for(auto file:{"record.json","blueprint.txt","preview.json"})fs::remove(staging/file,ignored);
    fs::remove(staging,ignored);
}

void HistoryDraft::stage(const fs::path& root,const Plan& plan,const Result& result,bool web,double compileMs){
    const auto key=id();
    const auto now=chrono::duration_cast<chrono::milliseconds>(chrono::system_clock::now().time_since_epoch()).count();
    const auto& form=plan.form;
    const auto& s=result.summary;
    // Only the inputs of Board.graph and Board.physical, never the original
    // FP export, production document, notes, session IDs or solver trace.
    auto layout=fields(result.layout,{"width","height","entities","machines","paths","copper",
                                      "quota_wires","reserve_wires","feed_wires","startup_wires"});
    layout["ir"]=fields(result.layout.at("ir"),{"modules"});
    J view={{"plan",fields(form,{"steps","supplies","targets","objectives","surplus","options"})},
            {"summary",fields(s,{"area","body_area","body_origin","body_span","ports","reserves","startup","startup_network","beacons","branch_flows"})}};
    view["layout"]=move(layout);
    auto raw=view.dump();
    ensure(raw.size()<=maxBytes&&result.code.size()<=maxBytes,tr("历史预览超过文件大小限制","Preview exceeds file size limit"));
    auto products=J::array();
    for(auto k:{"targets","objectives"})if(form.contains(k))
        for(auto& [name,_]:form.at(k).items())products.push_back(name);
    J info={{"schema","factorycc.history.v1"},{"id",key},{"created_ms",now},{"version",FCC_VERSION},{"build",FCC_BUILD},
            {"title",historyTitle(form)},{"products",move(products)},{"source",web?"web":"game"},{"mode",result.report.at("mode")},
            {"width",s.at("width")},{"height",s.at("height")},{"machines",s.at("machines")},{"steps",form.at("steps").size()},
            {"compile_ms",compileMs},
            {"entities",s.at("entities")},{"signature",s.at("sig")},{"blueprint_sha256",sha256(result.code)},{"preview_sha256",sha256(raw)}};
    const string header=info.dump(2);
    ensure(header.size()<=128*1024,tr("历史记录标题或产物列表过长","History title or product list is too long"));
    fs::create_directories(root);
    auto tmp=root/("."+key+".tmp");
    ensure(fs::create_directory(tmp),tr("无法创建历史目录","Cannot create history folder"));
    staging=move(tmp);
    destination=root/key;
    saveFile(staging/"preview.json",raw);
    saveFile(staging/"blueprint.txt",result.code);
    saveFile(staging/"record.json",header);
}

string HistoryDraft::publish(){
    if(destination.empty())return {};
    const auto key=destination.filename().string();
    fs::rename(staging,destination);
    staging.clear();
    return key;
}

J historyIndex(const fs::path& root){
    J rows=J::array();
    size_t skipped=0;
    if(!fs::exists(root))return {{"entries",move(rows)},{"skipped",0}};
    ensure(fs::is_directory(root),tr("历史路径必须指向目录。","The history path must be a directory."));
    for(const auto& entry:fs::directory_iterator(root)){
        auto name=entry.path().filename().u8string();
        string key(name.begin(),name.end());
        if(!recordId(key))continue;
        try{
            auto data=metadata(entry.path(),key);
            data.erase("preview_sha256");
            data.erase("blueprint_sha256");
            rows.push_back(move(data));
        }catch(const exception&){++skipped;}
    }
    sort(rows.begin(),rows.end(),[](const J& a,const J& b){
        return a.at("created_ms")>b.at("created_ms");
    });
    return {{"entries",move(rows)},{"skipped",skipped}};
}

J historyEntry(const fs::path& root,const string& key){
    ensure(recordId(key),tr("无效的历史编号","Invalid history ID"));
    auto folder=root/key;
    auto info=metadata(folder,key);
    auto code=readPart(folder/"blueprint.txt"),raw=readPart(folder/"preview.json");
    ensure(!code.empty()&&code.front()=='0'&&sha256(code)==str(info.at("blueprint_sha256"))&&sha256(raw)==str(info.at("preview_sha256")),
           tr("记录中的蓝图或预览文件已更改，无法确认二者一致。","The blueprint or preview changed. Cannot confirm that the two match."));
    J result=parse(raw);
    result["code"]=move(code);
    result["record"]=move(info);
    return result;
}

// Retention is opt-in and only runs after publishing a new compilation.
// Never walk subtrees or remove an unrecognised or modified file.
bool trimHistory(const fs::path& root,int limit,const string& newest){
    if(limit<=0||newest.empty())return true;
    try{
        const auto index=historyIndex(root);
        if(index.at("entries").size()<=size_t(limit))return true;
        int keep=limit-1;
        bool complete=true;
        for(const auto& row:index.at("entries")){
            const string key=str(row.at("id"));
            if(key==newest)continue;
            try{
                const auto dir=root/key;
                // Check both content hashes and all three regular files.
                historyEntry(root,key);
                if(distance(fs::directory_iterator(dir),fs::directory_iterator{})!=3){
                    complete=false;continue;
                }
                // Incomplete entries and folders with personal files must
                // never displace an intact copy within the requested limit.
                if(keep>0){--keep;continue;}
                for(auto name:{"record.json","blueprint.txt","preview.json"})fs::remove(dir/name);
                fs::remove(dir);
            }catch(const exception&){complete=false;}
        }
        return complete;
    }catch(const exception&){return false;}
}
} // namespace fcc
