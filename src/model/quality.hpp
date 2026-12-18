#pragma once
#include <fcc/model.hpp>
#include <fcc/language.hpp>

namespace fcc {
// Link only ports that follow the selected recipe quality at every
// measured grade. Fixed/converted ports keep their own measured grades.
class MaterialGrades {
    struct Group {
        vector<string> items;
        vector<string> options;
        string fixed;
    };
    map<string,string> parent,recipe;
    set<string> dependent;
    map<string,Group> groups;
    string root(string k){
        auto& next=parent.at(k);
        return next==k?k:next=root(next);
    }
    static void bind(string& value,const string& grade,const string& key){
        if(!value.empty()&&value!=grade)throw Issue(Outcome::Infeasible,"QUALITY_CONFLICT",
            localizedFormat("{} 的品质要求冲突，分别为 {} 和 {}。","{} requires two different qualities, {} and {}.",key,value,grade),
            {{"material",key},{"first",value},{"second",grade}});
        value=grade;
    }
public:
    explicit MaterialGrades(const J& ir){
        auto& nets=ir.at("nets");
        for(auto& [k,n]:nets.items())if(n.contains("quality_options"))parent[k]=k;
        if(parent.empty())return;
        for(auto& m:ir.at("modules"))if(m.contains("quality_modes")){
            auto& modes=m.at("quality_modes");
            string first;
            for(auto& [k,_]:modes.at("normal").at("items").items()){
                if(!parent.contains(k))continue;
                bool linked=true;
                for(auto& [grade,v]:modes.items())if(v.at("items").at(k)!=grade){linked=false;break;}
                if(!linked){
                    dependent.insert(k);
                    continue;
                }
                if(first.empty())first=k;
                else parent[root(k)]=root(first);
            }
            if(!first.empty())recipe.emplace(str(m.at("id")),first);
        }
        for(auto& [k,_]:parent){
            auto& g=groups[root(k)];
            auto& n=nets.at(k);
            auto& opts=n.at("quality_options");
            if(g.items.empty()){
                for(auto& [q,v]:opts.items())g.options.push_back(q);
                ranges::sort(g.options,{},[&](const string& q){return pair{opts.at(q).at("level").get<int>(),q};});
            }else erase_if(g.options,[&](const string& q){return !opts.contains(q);});
            g.items.push_back(k);
            if(n.contains("fixed_quality"))bind(g.fixed,str(n.at("fixed_quality")),k);
        }
        for(auto& m:ir.at("modules")){
            auto id=str(m.at("id"));
            if(!recipe.contains(id))continue;
            auto& g=groups.at(root(recipe.at(id)));
            erase_if(g.options,[&](const string& q){return !m.at("quality_modes").contains(q);});
            if(m.contains("fixed_quality"))bind(g.fixed,str(m.at("fixed_quality")),id);
        }
    }
    void describe(J& form,const J& ir)const{
        for(auto& [_,g]:groups)if(g.options.size()>1){
            auto& k=g.items.front();
            if(ranges::any_of(g.items,[&](auto& key){return dependent.contains(key);}))continue;
            form["quality_groups"][k]={{"items",g.items},{"choices",g.options},{"locked",!g.fixed.empty()},
                {"selected",ir.at("nets").at(k).value("quality","normal")}};
        }
    }
    void assign(J& ir){
        auto& nets=ir.at("nets");
        if(ir.contains("material_qualities")){
            auto& requested=ir.at("material_qualities");
            ensure(requested.is_object(),tr("请按物料指定品质","Choose quality by material"));
            for(auto& [k,q]:requested.items()){
                ensure(parent.contains(k)&&!str(q).empty(),tr("缺少物料品质测量 ","Missing item quality measurements for ")+k);
                bind(groups.at(root(k)).fixed,str(q),k);
            }
        }
        // Propagate measured conversions, e.g. a fixed normal byproduct
        // of a rare recipe. Conflicting producers cannot share one net.
        set<string> unresolved;
        for(auto& k:dependent)if(groups.at(root(k)).fixed.empty())unresolved.insert(root(k));
        while(!unresolved.empty()){
            auto before=unresolved.size();
            for(auto& m:ir.at("modules"))if(m.contains("quality_modes")){
                auto id=str(m.at("id"));
                string grade="normal";
                if(recipe.contains(id)){
                    auto source=root(recipe.at(id));
                    if(unresolved.contains(source))continue;
                    if(!groups.at(source).fixed.empty())grade=groups.at(source).fixed;
                }
                if(!m.at("quality_modes").contains(grade))continue;
                for(auto& [k,q]:m.at("quality_modes").at(grade).at("items").items())
                    if(dependent.contains(k)&&(!recipe.contains(id)||root(k)!=root(recipe.at(id)))){
                        auto target=root(k);
                        bind(groups.at(target).fixed,str(q),k);
                        unresolved.erase(target);
                    }
            }
            if(before==unresolved.size())throw Issue(Outcome::Unsupported,"QUALITY_CYCLE",
                tr("无法从实测配方确定回流品质 ","Cannot determine return quality from measured recipes: ")+*unresolved.begin());
        }
        map<string,string> selected;
        for(auto& [_,g]:groups){
            auto grade=g.fixed.empty()?"normal":g.fixed;
            if(ranges::find(g.options,grade)==g.options.end())throw Issue(Outcome::Infeasible,"QUALITY_LOCKED",
                tr("物料品质未解锁或配方不允许 ","Quality locked or unavailable for recipe: ")+g.items.front()+" / "+grade);
            for(auto& k:g.items)selected[k]=grade;
        }
        for(auto& m:ir.at("modules"))if(m.contains("quality_modes")){
            auto id=str(m.at("id"));
            auto grade=recipe.contains(id)?selected.at(recipe.at(id)):"normal";
            auto& mode=m.at("quality_modes").at(grade);
            if(grade=="normal")m.erase("recipe_quality");else m["recipe_quality"]=grade;
            for(auto& [k,q]:mode.at("items").items())if(nets.contains(k))bind(selected.at(k),str(q),k);
            if(mode.contains("rolls"))for(auto& u:m.at("ports")){
                auto k=str(u.at("net"));
                if(u.at("side")!="out"||!mode.at("rolls").contains(k))continue;
                double share=u.value("quality_share",1.);
                auto parts=mode.at("rolls").at(k);
                for(auto& p:parts)p=p.get<double>()*share;
                auto base=selected.at(k);
                if(share<1)parts[base]=parts.value(base,0.)+1-share;
                if(parts.size()==1&&parts.contains(base))u.erase("qualities");else u["qualities"]=move(parts);
            }
        }
        // Use the actual amount consumed per research cycle. Reapplying
        // settings must never divide the input a second time.
        for(auto& m:ir.at("modules"))if(m.value("machine_type","")=="lab")
            for(auto& u:m.at("ports")){
                auto k=str(u.at("net"));
                if(!selected.contains(k))continue;
                auto& n=nets.at(k);
                auto prev=n.value("quality","normal");
                auto grade=selected.at(k);
                if(prev==grade)continue;
                auto& profiles=n.at("quality_options");
                double old=u.at("amount");
                double amount=old*profiles.at(prev).at("capacity").get<double>()/profiles.at(grade).at("capacity").get<double>();
                double supply=n.at("supply").get<double>()+(amount-old)*m.at("crafts").get<double>();
                if(supply<1.e-9||n.contains("consumption_target"))throw Issue(Outcome::Infeasible,"QUALITY_BALANCE",
                    tr("科技包品质改变了供需，请先在 FP 中调整厂内供给或消耗目标 ","Science quality changes the balance. Adjust internal supply or the consumption target in FP for ")+k);
                n["supply"]=supply;
                u["amount"]=amount;
            }
        for(auto& [k,grade]:selected){
            auto& n=nets.at(k);
            if(grade=="normal")n.erase("quality");else n["quality"]=grade;
            if(n.contains("spoil")){
                auto& profile=n.at("quality_options").at(grade);
                auto& life=n.at("spoil");
                life["ticks"]=profile.at("ticks");
                if(profile.contains("result_quality"))life["result_quality"]=profile.at("result_quality");
            }
        }
        for(auto& m:ir.at("modules"))if(m.value("machine_type","")=="container"&&m.contains("quality_modes")){
            auto& n=nets.at(str(m.at("ports")[0].at("net")));
            m["cycle"]=n.at("spoil").at("ticks").get<double>()/(60*n.at("stack_size").get<double>());
        }
    }
};
}
