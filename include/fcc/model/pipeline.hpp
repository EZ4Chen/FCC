#pragma once
#include <fcc/model.hpp>
#include <array>
#include <climits>
#include <optional>

namespace fcc {
inline bool needsFluidSockets(const J& nets,const J& pins,const J& device){
    if(std::ranges::any_of(pins,[&](const J& pin){
        const auto& key=pin.at("net").get_ref<const std::string&>();
        return nets.contains(key)&&nets.at(key).at("kind")=="fluid";
    }))return true;
    // Module::bind retains filtered through ports even without a recipe rate.
    auto ports=device.find("fluid_ports");
    return ports!=device.end()&&std::ranges::any_of(*ports,[](const J& p){return p.contains("filter");})&&
           std::ranges::any_of(nets,[](const J& n){return n.at("kind")=="fluid";});
}

// Geometry belongs to the installed prototype. A port's production role
// cannot tell us whether it extends a two-way segment.
struct PipelineBox {
    double limit;
    std::array<double,4> bounds;

    [[noreturn]] static void missing(const std::string& name,const char* field){
        throw Issue(Outcome::Unsupported,"PIPELINE_DATA_REQUIRED",
            name+" ("+field+") "+tr(
                "缺少有效的管网实测数据。请在原游戏环境中使用配套版本的 FCC Mod，重新连接后编译，或重新导出快照。",
                "Missing or invalid pipeline measurements. Use the matching FCC mod in the original game, then reconnect and compile or export a fresh snapshot."),
            {{"device",name},{"field",field}});
    }
    static PipelineBox read(const J& device,const std::string& name){
        auto it=device.find("pipeline");
        if(it==device.end()||!it->is_object())missing(name,"pipeline");
        auto limit=it->find("limit"),bounds=it->find("bounds");
        if(limit==it->end()||!limit->is_number()||!std::isfinite(limit->get<double>())||*limit<0)
            missing(name,"pipeline.limit");
        if(bounds==it->end()||!bounds->is_array()||bounds->size()!=4||
           !std::ranges::all_of(*bounds,[](const J& n){return n.is_number()&&std::isfinite(n.get<double>());})||
           (*bounds)[0]>(*bounds)[2]||(*bounds)[1]>(*bounds)[3])missing(name,"pipeline.bounds");
        return {*limit,*bounds};
    }
    static std::optional<PipelineBox> socket(const J& port,const std::string& name){
        auto flow=port.find("flow_direction");
        if(flow==port.end()||(*flow!="input"&&*flow!="output"&&*flow!="input-output"))
            missing(name,"flow_direction");
        auto index=port.find("index");
        if(index==port.end()||!index->is_number_integer()||*index<1||*index>INT_MAX)missing(name,"index");
        for(auto field:{"direction","x","y"}){
            auto v=port.find(field);
            if(v==port.end()||!v->is_number()||!std::isfinite(v->get<double>()))missing(name,field);
        }
        if(*flow=="input-output")return read(port,name);
        return std::nullopt;
    }
};
}
