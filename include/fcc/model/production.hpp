#pragma once
#include <nlohmann/json.hpp>
#include <limits>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace fcc::production {
// An incidence index for ONE resolved production contract. Indices, not
// pointers into the JSON or a machine bank, survive moving/copying a plant.
// Keep the contract's network identity. Do not regroup by prototype name:
// quality and temperature constraints belong to the original descriptors.
enum class Role { Product, Ingredient, Fuel, Import, Delivery, Surplus };
struct Port {
    int material,step,slot;
    Role role;
    double batch,rate; // gross units per craft and expected units per second
    bool source()const{return role==Role::Product||role==Role::Import;}
    bool external()const{return step<0;}
};
struct Material {
    std::string key;
    bool fluid;
    std::vector<int> sources,sinks;
};
struct Operation {
    std::string id;
    int first,count;
    double crafts;
    std::vector<int> ports;
};
struct Graph {
    std::vector<Operation> steps;
    std::vector<Material> materials;
    std::vector<Port> ports;
    std::map<std::string,int> index;

    explicit Graph(const nlohmann::json& ir){
        const auto& nets=ir.at("nets");
        materials.reserve(nets.size());
        steps.reserve(ir.at("modules").size());
        auto add=[&](Port p){
            auto& net=materials.at(p.material);
            int id=int(ports.size());
            (p.source()?net.sources:net.sinks).push_back(id);
            if(!p.external())steps.at(p.step).ports.push_back(id);
            ports.push_back(p);
        };
        for(auto& [key,n]:nets.items()){
            int i=int(materials.size());
            index.emplace(key,i);
            materials.push_back({key,n.at("kind")=="fluid"});
            double supply=n.at("supply"),demand=n.at("demand"),extra=n.value("surplus",0.);
            if(supply>0)add({i,-1,-1,Role::Import,0,supply});
            if(demand>extra)add({i,-1,-1,Role::Delivery,0,demand-extra});
            if(extra>0)add({i,-1,-1,Role::Surplus,0,extra});
        }
        int first=0;
        for(const auto& row:ir.at("modules")){
            int step=int(steps.size());
            steps.push_back({row.at("id"),first,row.at("count"),row.at("crafts")});
            if(steps.back().count<0||steps.back().count>std::numeric_limits<int>::max()-first)
                throw std::out_of_range("invalid machine index range");
            first+=steps.back().count;
            auto bind=[&](const nlohmann::json& pin,int slot,Role role){
                double batch=pin.at("amount");
                int k=index.at(pin.at("net").get_ref<const std::string&>());
                add({k,step,slot,role,batch,batch*steps.back().crafts});
            };
            int slot=0;
            for(const auto& pin:row.at("ports"))
                bind(pin,slot++,pin.at("side")=="out"?Role::Product:Role::Ingredient);
            if(row.contains("fuel"))bind(row.at("fuel"),-1,Role::Fuel);
        }
    }
    const Material& material(const std::string& key)const{return materials.at(index.at(key));}
    // The contract remains authoritative for correlated draws, freshness,
    // service targets and device options. Never infer them from a mean rate.
    const nlohmann::json& definition(const nlohmann::json& ir,const Port& p)const{
        if(p.external())return ir.at("nets").at(materials.at(p.material).key);
        const auto& row=ir.at("modules").at(p.step);
        return p.role==Role::Fuel?row.at("fuel"):row.at("ports").at(p.slot);
    }
};
} // namespace fcc::production
