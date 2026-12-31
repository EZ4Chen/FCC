#pragma once

// Project onto the structural choices before expanding any socket/pose
// siblings. The all-off case is the ordinary parent, never a paid duplicate.
void combinedPorts(const J& hardware){
    auto ir=smallPlant(hardware);
    for(string key:{"left","right"}){
        auto feed="raw-"+key,part="product-"+key;
        ir["nets"][key]=item();
        ir["nets"][feed]=item(1);
        ir["nets"][part]=item(0,2);
        auto source=smallRow(key,feed.c_str(),key.c_str());
        source["ports"][1]["amount"]=2;
        ir["modules"].push_back(source);
        for(int i:{1,2})ir["modules"].push_back(smallRow(key+to_string(i),key.c_str(),part.c_str()));
    }
    test::Physical fixture(ir);
    Hardware hw(fixture.hardware,fixture.ir);
    Problem p(fixture.ir,hw);
    Arrangement d;
    d.depth=1;d.effort=5;d.opposed=false;d.partition.handoffs.emplace();
    Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
    d.floor={60,62,{}};
    for(auto& bank:m.banks){
        auto& [id,machine]=bank.devices.front();
        auto it=ranges::find(bank.tracks,id<3?"left":"right",&Track::key);
        ensure(it!=bank.tracks.end()&&!it->taps.empty(),"missing port in combined parent");
        auto tap=it->taps.front().p;
        int center=15+30*(id/3);
        Point station{id%3?44:10,center+(id%3==1?-6:id%3==2?6:0)};
        Pose pose;
        pose.turn=((tap.x<machine.origin.x)!=(station.y>center))?3:1;
        pose.pos=station-bank.position(pose,tap);
        d.floor.poses.push_back(pose);
    }
    auto width=ir.at("optimization").at("samples").get<size_t>();
    PortSpace space(m,0,width);
    PortSpace::Work work;
    space.prepare(work);
    auto projection=[](const auto& step){
        pair<int,int> state{0,0};
        for(auto& op:step.moves){
            if(op.mode==PortMove::Paired)return pair{-1,-1};
            (op.key=="left"?state.first:state.second)=1+int(op.mode);
        }
        return state;
    };
    auto paused=space;
    auto saved=work;
    set<pair<int,int>> states{{0,0}};
    vector<pair<int,int>> order;
    bool reviewed=false;
    while(space.ready){
        auto step=*space.ready;
        auto state=projection(step);
        ensure(states.insert(state).second,"duplicate structural child");
        order.push_back(state);
        ++work.started;
        space.complete(work,1);
        if(order.size()==3){paused=space;saved=work;}
        if(state!=pair{1+int(PortMove::Ordered),1+int(PortMove::Ordered)})continue;
        auto proposal=d;
        mt19937 rng(0);
        auto adjacent=step;
        ensure(!JointNeighborhood::position(proposal,m,step,width),"parent pose unavailable");
        auto loc=ranges::find(step.visit.opened,JointChoices::Location,&JointChoices::Trial::Siblings::family);
        ensure(loc!=step.visit.opened.end()&&loc->count>1,"no joint movement at these stations");
        adjacent.visit.path.assign(step.visit.path.begin(),step.visit.path.begin()+loc->depth);
        adjacent.visit.path.push_back(1);
        PortSketch::apply(proposal,m,step.moves,rng,&step.visit,&step);
        ensure(proposal.network.devices.size()==2&&proposal.network.links.size()==6,
               "lost an independent branch or shared its identifier");
        ensure(step.child&&step.child->project()==proposal.network,"parent lost the chosen poses or modes");
        Trial prepared;
        proposal.prepare(m,prepared,1);
        auto parent=prepared.topology;
        ensure(parent&&parent->project()==proposal.network&&
               parent->graph.service.size()==prepared.s.circuits.size(),"graph binding lost exterior circuits");
        auto local=proposal;
        PortSpace::Proposal revise;
        revise.parent=parent;
        revise.moves.push_back({PortMove::Revise,"left",{},0,-1,Conflict::Controls});
        PortSketch::apply(local,m,revise.moves,rng,&revise.visit,&revise);
        ensure(local.network.devices.at(1)==proposal.network.devices.at(1)&&
               parent->project()==proposal.network&&revise.child->project()==local.network,
               "a local decision displaced or repriced an unrelated component");
        auto collision=proposal;
        collision.network.devices[1].p=collision.network.devices.front().p;
        bool refused=false;
        try{fixture.replay(collision.decisions());}catch(const invalid_argument&){refused=true;}
        ensure(refused,"conflicting splitters occupied the same cell");
        auto shifted=d;
        ensure(JointNeighborhood::position(shifted,m,adjacent,width),"sibling did not move");
        PortSketch::apply(shifted,m,adjacent.moves,rng,&adjacent.visit);
        ensure(fixture.replay(shifted.decisions()).metrics.at("verified"),
               "collision ruled out the same structure at a new location");
        auto generated=fixture.replay(proposal.decisions());
        reviewed=generated.metrics.at("verified");
    }
    vector<int> modes{0,1+PortMove::Sections,1+PortMove::Parallel,1+PortMove::Ordered,1+PortMove::Free};
    for(int a:modes)for(int b:modes)ensure(states.contains({a,b}),"lost structural child");
    ensure(reviewed&&states.contains({-1,-1})&&states.size()==26&&work.prefixes==0,
           "joint parent lost paired or independently enabled materials");
    for(size_t i=3;i<order.size();++i){
        ensure(paused.ready&&projection(*paused.ready)==order[i],"wrong resumed child");
        ++saved.started;
        paused.complete(saved,1);
    }
    ensure(!paused.ready&&saved.started==work.started,"paused page repeated");
    paused.restart(saved);
    ensure(paused.ready&&projection(*paused.ready)==order.front(),"stale exclusion after parent change");
    cout<<"D2 material combinations="<<states.size()<<" concurrent splits verified="<<reviewed<<'\n';

    // Changing the inlet count and removing a hand-off create new
    // mappings. Try both orders. The remaining draw can branch again
    // exactly when both consumers have ordinary belt contacts.
    ir["nets"].erase("raw-right");
    ir["nets"]["raw-left"]=item(2);
    ir["modules"][3]["ports"][0]["net"]="raw-left";
    test::Physical shared(ir);
    Hardware devices(shared.hardware,shared.ir);
    Problem both(shared.ir,devices);
    map<pair<int,bool>,size_t> cardinality;
    for(int n:{1,2,2,1})for(bool hand:{true,false}){
        Partition selected;
        if(n>InletPlan::minimum(both,"raw-left",both.maxTier))selected.inlets["raw-left"]=n;
        selected.handoffs.emplace();
        if(hand)selected.handoffs->emplace("left",0,1);
        Mapping rows(both,both.limit,false,2,selected);
        PortSpace rebuilt(rows,0,width);
        PortSpace::Work current;
        rebuilt.prepare(current);
        bool left=false;
        while(rebuilt.ready){
            for(auto& op:rebuilt.ready->moves)left|=op.key=="left"&&op.mode==PortMove::Ordered;
            ++current.started;
            rebuilt.complete(current,0);
        }
        auto [prior,fresh]=cardinality.emplace(pair{n,hand},size_t(current.started));
        ensure(prior->second==size_t(current.started)&&InletPlan::count(both,"raw-left",rows.feeds.counts)==n&&left!=hand,
               "old hand-off or inlet assignment constrained a new mapping");
    }
    ensure(cardinality.size()==4,"missing remap corner");
    cout<<"D2 rebuilt inlet and handoff combinations="<<cardinality.size()<<'\n';
}

// L3. Fix only the physical witness under test. Each internal station is
// a real machine port. All raw inputs and final products use normal routing.
// Two arms of a shared source feed two equal-output distributors. Their
// available totals must be solved together with the two downstream merges.
void jointBranchFlow(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["allowed_devices"]["belts"].push_back("fast-transport-belt");
    ir["signals"]="strong";
    auto g=smallRow("g","feed","x");
    g["ports"][1]["amount"]=4;
    ir["modules"]={g,smallRow("a","x","one",2),smallRow("b","x","two",2)};
    ir["nets"]={{"feed",item(1)},{"x",item()},{"one",item(0,1)},{"two",item(0,1)}};
    test::Physical fixture(ir);
    Hardware kit(fixture.hardware,fixture.ir);
    kit.belts.at(1).speed=2;kit.belts.at(2).speed=8;
    auto arm=kit.arms.front();
    arm.full=false;arm.hand=1;arm.swings=10;
    kit.arms={arm};
    Problem p(fixture.ir,kit);
    FactoryState state;
    state.width=48;state.height=36;
    for(int i=0;i<3;++i)state.machines.push_back({{},0,1.});
    for(int id=0;id<4;++id){
        state.assets.push_back({{1,id},arm.name,0,0,"x"});
        state.tracks.push_back({"x",id,1,1,{{std::max(0,id-1),{0,id},id<2?2.:-2.,id}}});
    }
    PortPlan plan;
    plan.pooled.insert("x");
    for(int i=0;i<4;++i)plan.devices.push_back({{12,4+6*i},1,1,kit.belts.at(2).splitter,-1,{},i<2});
    plan.links={{0,0,-1,0},{1,0,-2,0},{-1,0,-3,0,1},{-1,1,-4,0},
                {-2,0,-3,1},{-2,1,-4,1,1},{-3,0,2,0},{-4,0,3,0}};
    auto actual=PortPlan::read(plan.encode(),state.width*state.height);
    BeltNetwork net(p,state,actual);
    for(int j=2;j<6;++j)
        ensure(fcc::rates::balanced(net.streams[j].at("x").rate,0.,1.),"joint flow did not reach physical branch");
    ensure(net.projection.blocks==1&&state.tracks[0].rate()==2&&state.tracks[1].rate()==2,
           "kept the first shared-inventory witness");
    auto fixed=actual;
    fixed.pooled.clear();
    auto separate=state;
    BeltNetwork unpooled(p,separate,fixed);
    for(int j=2;j<6;++j)
        ensure(fcc::rates::balanced(unpooled.streams[j].at("x").rate,0.,1.),
               "equal split required a pooled inventory");
    // A cut can remove a pair of distributors, insert both at an edge,
    // and return to the original graph without altering other materials.
    auto root=TransportSearch::open(p,state,{"x"});
    root.explicitKeys.insert("x");
    int material=p.production.index.at("x");
    int a=root.station[0],b=root.station[2];
    int original=root.belt(a,0,b,0);
    root.belt(root.station[1],0,root.station[3],0);
    auto flat=root.project();
    auto branch=root;
    auto add=[&](int in,int out){
        auto device=plan.devices.front();device.equalLoad=false;
        return branch.device(device,in,out);
    };
    JointChoices::Trial grow;
    grow.path={1,0}; // one free split/merge pair, then stop
    branch.replace("x",{original},{},OpenPorts{grow},4,add);
    auto installed=branch.project();
    ensure(installed.devices.size()==2&&installed.links.size()==5&&root.project()==flat,
           "inserting devices lost the unchanged parent or component");
    auto opened=branch.edges("x");
    std::set<int> removed;
    for(auto [v,id]:branch.site)if(id<0)removed.insert(v);
    JointChoices::Trial shrink;
    branch.replace("x",{opened.back()},removed,OpenPorts{shrink},4,add);
    auto compact=branch.project();
    ensure(compact.devices.empty()&&compact.links.size()==2&&
           std::ranges::is_permutation(compact.links,flat.links),"device removal changed exterior sockets");
    auto s=state;
    BeltNetwork restored(p,s,compact);
    ensure(restored.stations.at("x").size()==4&&material==root.graph.nodes[a].material,
           "restored station graph did not close");
}

// Exercise the production scheduler, not a manually selected sketch. A
// validated trial has to survive serialization and independent compilation.
void graphAdmission(const J& hardware){
    auto ir=smallPlant(hardware);
    ir["modules"]={smallRow("a","feed","x"),smallRow("b","x","y"),smallRow("c","y","part")};
    ir["nets"]={{"feed",item(1)},{"part",item(0,1)},{"x",item()},{"y",item()}};
    ir["optimization"]["rounds"]=1;
    ir["optimization"]["passes"]=16;
    test::Physical plant(ir);
    auto run=plant.search();
    auto& profile=run.at("profile");
    portCoverage("Graph admission",profile);
    ensure(run.at("attempts")<=32&&profile.at("graph_constructed")>0&&profile.at("graph_closed")>0,
           "a free graph could not enter the physical queue");
    for(auto& e:run.at("trace"))if(e.value("graph_construction",false)&&e.value("reviewed",false)){
        for(auto& row:run.at("archive")){
            if(!row.at("placement").contains("network")||row.at("version")!=e.at("version")||
               row.at("generation")!=e.at("generation")||row.at("branch")!=e.at("branch"))continue;
            auto& network=row.at("placement").at("network");
            if(network.at("devices").size()<2||network.at("links").size()<4)continue;
            auto result=plant.replay(row.at("placement"));
            ensure(result.metrics.at("verified")&&result.metrics.at("residual")==0,
                   "ordinary search lost the material balance on graph replay");
            return;
        }
    }
    throw runtime_error("graph proposals did not survive the search and independent replay");
}

void junctionPlant(const J& hardware){
    graphAdmission(hardware);
    combinedPorts(hardware);
    jointBranchFlow(hardware);
    {
        // Two successive cuts. Reopening the internal graph exposes an
        // independent external tree. The next successful round must be
        // able to resume that combination on exactly this parent.
        auto ir=smallPlant(hardware);
        ir["optimization"]["rounds"]=2;
        ir["nets"]={{"in",item(2)},{"mid",item()},{"out",item(0,2)}};
        for(int i=0;i<4;++i)
            ir["modules"].push_back(smallRow("m"+to_string(i),i<2?"in":"mid",i<2?"mid":"out"));
        auto search=test::Physical(ir).search();
        auto& profile=search.at("profile");
        set<pair<int,int>> opened;
        bool served=false;
        for(auto& e:search.at("trace")){
            if(e.contains("junction_key")&&e.value("proposed_tree",false))
                opened.emplace(e.at("generation").get<int>(),e.at("version").get<int>());
            if(e.contains("topology_generation")&&e.contains("repair_generation")&&e.contains("joint_layout"))
                ensure(e.at("topology_generation")==e.at("repair_generation"),"joint move changed parent generation");
            if(!e.value("combined_tree",false))continue;
            int parent=e.at("topology_generation");
            if(parent<e.at("generation").get<int>()&&opened.contains({parent,e.at("topology_of").get<int>()}))
                served=true;
        }
        ensure(served&&profile.at("tree_resumed")>0&&search.at("attempts")<=24,
               "a successful window stranded the other material's branch");
    }
    int opened=0,attempted=0,reviewed=0;
    struct Station {int x,y,rate;string key="mid";};
    struct Hop {int from,out,to,in,rate,tier=0;};
    auto run=[&](const char* label,vector<Station> sites,vector<int> junctions,vector<Hop> hops,
                 bool compete=false){
        auto ir=smallPlant(hardware);
        bool tiers=ranges::any_of(hops,[](auto& e){return e.tier>1;});
        bool parallel=tiers&&!junctions.empty();
        bool divided=ranges::any_of(hops,[](auto& e){return e.out==1;});
        if(tiers)ir["allowed_devices"]["belts"].push_back("fast-transport-belt");
        if(compete){ir["signals"]="strong";ir["regulation"]="quota";}
        set<string> keys;
        map<string,int> outputs;
        for(int i=0;i<int(sites.size());++i){
            auto& [x,y,q,key]=sites[i];
            keys.insert(key);
            ir["nets"][key]=item();
            auto id="station"+to_string(i);
            if(q>0){
                auto feed="raw"+to_string(i);
                ir["nets"][feed]=item(1);
                auto row=smallRow(id,feed.c_str(),key.c_str());
                row["ports"][1]["amount"]=q;
                ir["modules"].push_back(row);
            }else{
                auto product=compete?"part"+to_string(i):"part-"+key;
                ir["nets"][product]=item(0,++outputs[product]);
                ir["modules"].push_back(smallRow(id,key.c_str(),product.c_str(),-q));
            }
        }
        test::Physical fixture(ir);
        bool extended=keys.size()==2&&sites.size()>4;
        if(divided&&!extended){
            auto search=fixture.search();
            portCoverage(label,search.at("profile"));
            ensure(search.at("attempts")<=ir.at("optimization").at("passes"),"extra junction budget");
            for(auto& e:search.at("trace")){
                opened+=e.contains("junction_proposals");
                if(e.contains("junction_key")){
                    ++attempted;
                    reviewed+=e.value("reviewed",false);
                    cout<<label<<" search reviewed="<<e.value("reviewed",false)
                        <<" devices="<<e.value("junction_devices",0)<<" "<<e.value("error",string{})<<'\n';
                }
            }
        }
        if(divided&&!tiers&&junctions.size()==2&&!extended){
            // Separate D2 exercise. Use the real successful batch path,
            // not a manually copied prefix or extra trials on the witness.
            auto multi=ir;
            multi["optimization"]["rounds"]=1;
            auto search=test::Physical(multi).search();
            auto& profile=search.at("profile");
            portCoverage("D2 two batches",profile);
            set<long long> tickets;
            int resumed=0;
            bool closed=false;
            for(auto& e:search.at("trace")){
                if(e.value("generation",-1)==0&&e.value("phase","")=="validated")closed=true;
                if(!e.contains("junction_key"))continue;
                ensure(tickets.insert(e.at("topology_ticket").get<long long>()).second,"a pending port trial ran twice");
                if(e.at("generation")>e.at("topology_generation"))++resumed;
            }
            ensure(closed&&resumed>0&&resumed==profile.at("port_resumed")&&
                   tickets.size()==profile.at("port_attempted")&&
                   search.at("attempts")<=2*ir.at("optimization").at("passes").get<int>(),
                   "a closed batch lost its port continuations or borrowed trials");
        }
        Hardware hw(fixture.hardware,fixture.ir);
        Problem p(fixture.ir,hw);
        if(compete)ensure(p.feeds.contains("mid"),"missing competing production goals");
        if(tiers)ensure(hw.count()==2&&hw.capacity("mid",1)<10&&hw.capacity("mid",1)>=5&&
                           hw.capacity("mid",2)>=10,"parallel witness has no capacity cut");
        Arrangement d;
        d.depth=1;d.effort=5;d.opposed=false;d.partition.handoffs.emplace();
        Mapping m(p,d.depth,d.opposed,d.gap,d.partition);
        d.floor={54,38,{}};
        Ids tracks(sites.size(),-1);
        map<int,bool> reverse;
        int first=0;
        for(auto& bank:m.banks){
            ensure(bank.devices.size()==1,"junction witness requires separate banks");
            auto& [id,machine]=bank.devices.front();
            auto& site=sites.at(id);
            auto it=ranges::find(bank.tracks,site.key,&Track::key);
            ensure(it!=bank.tracks.end()&&!it->taps.empty()&&it->rate()==site.rate&&
                   ranges::count(bank.tracks,site.key,&Track::key)==1,"incorrect machine margin");
            // Place the machine outside the channel regardless of which
            // face the actual mapping chose. All internal tracks run east.
            auto tap=it->taps[it->taps.size()/2].p;
            Pose pose;
            pose.turn=((tap.x<machine.origin.x)!=(site.y>18))?3:1;
            pose.pos=Point{site.x,site.y}-bank.position(pose,tap);
            d.floor.poses.push_back(pose);
            int track=tracks[id]=first+int(it-bank.tracks.begin());
            ensure(it->dir%2==0,"expected a longitudinal machine track");
            reverse[track]=(it->dir+pose.turn)%4!=1;
            first+=int(bank.tracks.size());
        }
        ensure(ranges::find(tracks,-1)==tracks.end(),"unbound junction station");
        bool mixed=keys.size()==2;
        if(keys.size()==3){
            // One material changes partners. Only a real selector can
            // release the first peer, even when its nominal balance is zero.
            auto state=d.stations(m);
            auto t=TransportSearch::open(p,state,keys);
            t.explicitKeys=keys;
            auto& belt=hw.belts.at(1);
            auto channel=[&](int from,int to){
                return t.belt(t.station.at(tracks[from]),0,t.station.at(tracks[to]),0);
            };
            int a=channel(0,3),b=channel(1,4),c=channel(2,5);
            t.share(a,b,{{16,18},1,0,belt.name},{{22,18},1,1,belt.splitter,1,"other"});
            auto suffix=t.edges("mid");
            auto onward=ranges::find_if(suffix,[&](int e){
                return t.graph.arcs.at(e).to==t.station.at(tracks[3]);
            });
            ensure(onward!=suffix.end(),"cannot reopen a separated channel");
            t.share(*onward,c,{{31,18},1,0,belt.name},{{38,18},1,1,belt.splitter,1,"third"});
            d.network=t.project();
            auto typed=BeltNetwork(p,state,d.network);
            ensure(typed.nodes.at(~0).items.contains("other")&&typed.nodes.at(~2).items.contains("third"),
                   "lost a lane partner");
            auto bad=d.network;
            bad.devices[1].filter="third";
            bool rejected=false;
            try{BeltNetwork invalid(p,state,bad);}catch(const Blocked&){rejected=true;}
            ensure(rejected,"unreachable filter accepted");
            mt19937 random(0);
            d.plan(m,random,0);
            d.orient(m,[&](int id,set<int>& flipped,int local){
                if(reverse.contains(id)&&reverse.at(id))flipped.insert(local);
                else flipped.erase(local);
            });
            auto built=fixture.replay(d.decisions());
            ensure(built.metrics.at("verified"),"partner exchange failed verification");
            cout<<label<<" verified\n";
            return;
        }
        for(int x:junctions){
            bool join=mixed&&d.network.devices.empty();
            auto& belt=hw.belts.at(parallel?2:1);
            d.network.devices.push_back({{x,18},1,join?0:1,join?belt.name:belt.splitter,
                                         mixed&&!join&&d.network.devices.size()==1?1:-1,
                                         mixed&&!join&&d.network.devices.size()==1?"other":""});
        }
        auto node=[&](int i){return i<0?i:tracks.at(i);};
        using Edge=array<int,4>;
        map<string,map<Edge,pair<int,int>>> expected;
        for(auto [a,out,b,in,rate,tier]:hops){
            d.network.links.push_back({node(a),out,node(b),in,tier});
            for(auto& k:keys){
                if((a>=0&&sites[a].key!=k)||(b>=0&&sites[b].key!=k))continue;
                int lane=mixed&&a<0&&b<0?int(k=="other"):-1;
                expected[k][{node(a),out,node(b),in}]={rate,lane};
            }
        }
        mt19937 rng(0);
        if(extended){
            auto state=d.stations(m);
            auto original=d.network;
            JointChoices::Trial trial;
            PortSketch::extend(p,state,d.network,trial,{});
            ensure(original==d.network&&!trial.opened.empty(),"lost short share or missing extended candidate");
            trial={};trial.path={1};
            PortSketch::extend(p,state,d.network,trial,{});
            ensure(original!=d.network,"no shared section edit");
            auto witness=BeltNetwork(p,state,d.network);
            bool fork=junctions.size()>2;
            int at=fork?~1:tracks[2];
            auto& junction=witness.nodes.at(at);
            ensure(junction.items.size()==2&&junction.outputs()==1+int(fork),"lanes missing on shared node");
            auto& input=witness.streams.at(junction.in[0]);
            auto& output=witness.streams.at(junction.out[0]);
            ensure(input.at("mid").rate==2&&output.at("mid").rate==1&&
                   input.at("other").rate==1+int(fork)&&output.at("other").rate==1,
                   "pickup or fork destroyed a channel");
            state.network=make_shared<BeltNetwork>(witness);
            auto captured=TransportSearch::capture(p,state,keys);
            ensure(captured->project()==d.network&&captured->coupled({"mid"})==keys,
                   "shared channels changed on recapture");
            d.plan(m,rng,0);
            d.orient(m,[&](int id,set<int>& flipped,int local){
                if(auto it=reverse.find(id);it!=reverse.end()){
                    if(it->second)flipped.insert(local);
                    else flipped.erase(local);
                }
            });
            auto built=fixture.replay(d.decisions());
            if(!fork){
                bool filtered=false;
                for(auto& path:built.layout.at("paths"))if(path.at("key")=="mid")
                    for(auto& tap:path.at("taps"))if(tap[0]==3){
                        auto& hand=built.layout.at("entities").at(tap[2].get<int>()-1);
                        filtered=hand.value("use_filters",false)&&hand.at("filters")[0].at("name")=="mid";
                    }
                ensure(filtered,"unfiltered pickup on continuing shared belt");
            }
            cout<<label<<" extended and verified\n";
            return;
        }
        if(sites.size()==4&&keys.size()==1&&ranges::count(sites,1,&Station::rate)==2){
            auto offers=PortMove::offers(m,0);
            auto shared=ranges::find(offers,PortMove::Shared,&PortMove::mode);
            ensure(shared!=offers.end(),"no merge-trunk-branch proposal");
            auto proposal=d;
            proposal.network={};
            JointChoices::Trial visit;
            PortSketch::apply(proposal,m,vector{*shared},rng,&visit);
            ensure(proposal.network.devices.size()==2&&proposal.network.links.size()==5&&
                   fixture.replay(proposal.decisions()).metrics.at("verified"),
                   "joint trunk did not survive physical replay");
            cout<<label<<" shared trunk verified\n";
        }
        // Only supply the station poses. Neither the port graph nor any
        // device location or branch flow is passed to the generator.
        if(!junctions.empty()){
            bool found=false;
            for(auto& offer:PortMove::offers(m,0)){
                auto proposal=d;
                proposal.network={};
                try{PortSketch::apply(proposal,m,offer,rng);}catch(const Blocked&){continue;}
                auto sockets=[](const PortPlan& plan){
                    set<Edge> edges;
                    for(auto& e:plan.links)edges.emplace(Edge{e.from,e.out,e.to,e.in});
                    return edges;
                };
                if(sockets(proposal.network)!=sockets(d.network))continue;
                auto generated=fixture.replay(proposal.decisions());
                ensure(generated.metrics.at("verified"),"unverified generated junction");
                cout<<label<<" generated devices="<<proposal.network.devices.size()
                    <<" links="<<proposal.network.links.size()<<'\n';
                found=true;break;
            }
            ensure(found,"the physical witness was missing from the generic port neighbourhood");
        }
        d.plan(m,rng,0);
        d.orient(m,[&](int id,set<int>& flipped,int local){
            if(auto it=reverse.find(id);it!=reverse.end()){
                if(it->second)flipped.insert(local);
                else flipped.erase(local);
            }
        });
        auto built=fixture.replay(d.decisions());
        measure(label,built);
        if(mixed){
            Trial joined;
            d.prepare(m,joined,1);
            auto original=joined.topology;
            ensure(original->project()==d.network&&original->coupled({"mid"})==set<string>{"mid","other"},
                   "lost physical identity of shared channels");
            auto detached=d;
            PortSpace::Proposal change;
            change.parent=original;
            change.moves={{PortMove::Free,"mid"}};
            PortSketch::apply(detached,m,change.moves,rng,&change.visit,&change);
            ensure(change.child&&change.child->explicitKeys==set<string>{"mid","other"}&&
                   change.child->coupled({"mid"})==set<string>{"mid"}&&
                   change.child->project()==detached.network&&original->project()==d.network,
                   "editing one lane silently fixed or erased its partner");
            Trial rebound;
            detached.prepare(m,rebound,2);
            ensure(rebound.topology->project()==detached.network,"released channels changed during binding");
        }
        auto& entities=built.layout.at("entities");
        set<int> splitters;
        for(auto& e:entities)if(hw.splitters.contains(str(e.at("name")))){
            splitters.insert(e.at("entity_number").get<int>());
            if(mixed)ensure(e.at("filter").at("name")=="other"&&e.at("output_priority")=="right",
                            "missing physical lane separator");
            else ensure(!e.contains("filter")&&!e.contains("output_priority"),
                        "equal service changed to filtering or priority");
        }
        ensure(splitters.size()==junctions.size()-size_t(mixed),"wrong number of physical distributors");
        ensure(built.summary.at("branches")==int(divided&&!mixed),"missing or duplicate junction fork");
        auto joined=ranges::any_of(hops,[](auto& e){return e.in==1;});
        ensure(built.summary.value("junction_merges",0)==int(joined&&!mixed),"wrong number of physical joins");
        if(!splitters.empty()){
            // A passive distributor is also a policy. Corrupt the final
            // blueprint, leaving the reference layout and its rates intact.
            auto bp=J::parse(decode(built.code.substr(1))).at("blueprint");
            auto audit=[&]{signals::assess(fixture.ir,built.layout,bp.at("entities"),bp.value("wires",J::array()));};
            auto mustReject=[&](const char* why){
                try{audit();}catch(const invalid_argument&){return;}
                throw runtime_error(why);
            };
            audit();
            for(auto& e:bp.at("entities"))if(splitters.contains(e.at("entity_number").get<int>())){
                auto original=e;
                e["input_priority"]="left";
                mustReject("a new input priority bypassed junction review");
                e=original;
                e["output_priority"]=mixed?"left":"right";
                mustReject("a new output priority bypassed junction review");
                e=original;
                if(mixed){
                    e["filter"]["name"]="mid";
                    mustReject("incorrect separation filter in the exported blueprint");
                    e=original;
                }
            }
            auto meters=built.layout.value("feed_shares",J::array());
            if(compete&&divided)ensure(meters.empty(),"meter on separated users");
            if(compete&&!divided){
                ensure(meters.size()==2,"competing serial draws lost their meters after a merge");
                auto& paths=built.layout.at("paths");
                auto path=ranges::find_if(paths,[](auto& v){return v.at("key")=="mid";});
                ensure(path!=paths.end()&&ranges::count_if(path->at("passage"),[](auto& row){
                    return row.size()==5&&row.at(4).size()==1;
                })==1,"meter audit lost the second incoming path");
                built.layout.at("feed_shares").clear();
                mustReject("unmetered serial demands after merge");
            }
        }
        vector<double> margins(sites.size());
        vector<int> middle;
        set<int> branches;
        for(auto& path:built.layout.at("paths")){
            auto key=str(path.at("key"));
            if(!keys.contains(key))continue;
            auto& missing=expected.at(key);
            set<int> ids;
            for(int id:path.at("assets"))ensure(ids.insert(id).second,"duplicate path asset");
            ensure(ranges::includes(ids,splitters),"missing distributor in physical path");
            if(mixed){
                auto& service=path.at("services");
                ensure(service.size()==1&&ids.contains(service[0].at("entity").get<int>())&&
                       service[0].at("kind")==(key=="mid"?"left_lane":"right_lane"),
                       "mixed join lost its lane or treated a filter as a two-way service");
            }
            for(auto& tap:path.at("taps")){
                int i=tap[0].get<int>()-1;
                ensure(sites.at(i).key==key&&ids.contains(tap[1].get<int>())&&tap[2]>0,
                       "missing machine contact on junction path");
                margins.at(i)+=tap[3].get<double>();
            }
            for(auto& c:path.at("connections")){
                Edge edge{c.at("from"),c.at("out"),c.at("to"),c.at("in")};
                auto it=missing.find(edge);
                ensure(it!=missing.end()&&abs(c.at("rate").get<double>()-it->second.first)<eps&&
                       c.at("lane")==it->second.second,"wrong connection, lane or load");
                auto assets=c.at("assets").get<vector<int>>();
                ensure(!assets.empty(),"empty routed connection");
                for(int id:assets)ensure(ids.contains(id),"connection outside physical path");
                if(tiers){
                    bool checked=false;
                    auto gradeRequest=ranges::find_if(d.network.links,[&](auto& e){
                        return Edge{e.from,e.out,e.to,e.in}==edge;
                    });
                    ensure(gradeRequest!=d.network.links.end(),"extra graded connection");
                    for(int id:assets){
                        auto grade=hw.grades.find(str(entities.at(id-1).at("name")));
                        if(grade==hw.grades.end())continue;
                        ensure(grade->second==gradeRequest->tier,"ignored the selected segment tier");
                        ensure(branches.insert(id).second,"parallel branches reuse one belt");
                        checked=true;
                    }
                    ensure(checked,"parallel connection has no conveyor");
                }
                if(it->second.second>=0){
                    if(middle.empty())middle=assets;
                    else ensure(middle==assets,"mixed channels were built as independent belts");
                }
                missing.erase(it);
            }
        }
        for(auto& [_,edges]:expected)ensure(edges.empty(),"missing junction connection");
        for(int i=0;i<int(sites.size());++i)
            ensure(abs(margins[i]-sites[i].rate)<eps,"changed gross machine rate");
        if(sites.size()==5){
            map<pair<int,int>,double> deliveries;
            for(auto& row:built.layout.at("shipments"))if(row[0]=="mid")
                deliveries[{row[1].get<int>()-1,row[2].get<int>()-1}]+=row[3].get<double>();
            ensure(deliveries==map<pair<int,int>,double>{{{0,3},1},{{0,4},1},{{1,3},1},{{2,4},1}},
                   "a local injection reached the opposite branch");
        }
        auto reject=[&](PortPlan changed,const char* reason){
            auto bad=d;bad.network=move(changed);
            J document=built.design;
            auto& placement=document.at("placement");
            placement.at("physical")=bad.decisions();
            bool reconstructing=false;
            Progress progress{[&](auto){reconstructing=true;},[](bool,int){},{}};
            auto failure=[&](){
                try{Compiler({}).verify(document,"static",progress);}
                catch(const invalid_argument& ex){return string(ex.what());}
                throw runtime_error(reason);
            };
            auto signature=failure();
            ensure(!reconstructing,"unsigned edits reached reconstruction");
            document["verification"]["design"]=digest(J::array({document.at("production"),placement}));
            auto physical=failure();
            ensure(reconstructing&&physical!=signature,"only the outer signature rejected an illegal decision");
            try{invokePhysical(fixture.ir,fixture.hardware,bad.decisions(),true);}
            catch(const invalid_argument& ex){
                ensure(physical==ex.what(),"verification missed the physical constraint");
                return;
            }
            throw runtime_error(reason);
        };
        auto bad=d.network;
        if(mixed){
            Trial trial;
            RouteFeedback feedback;
            d.prepare(m,trial,0);d.realize(p,trial,feedback);
            TransportDemand loads;
            auto audit=review(p,trial.s,trial.wires,&loads);
            auto& join=d.network.devices.front();auto& separator=d.network.devices.back();
            for(int i:{0,1}){
                auto& source=sites[i];auto& sink=sites[i+2];
                auto& load=loads.at(source.key);
                int length=distance({source.x,source.y},join.p)+distance(join.p,separator.p)
                          +distance(separator.cell(i),{sink.x,sink.y});
                ensure(load.ordered==length&&load.steps>=length,"wrong per-material junction distance");
            }
            // Each surface belt has one successor. A splitter can use
            // both mouths. Account for each buried gap exactly once.
            int steps=0,turns=0,tunnels=0;
            set<pair<int,int>> pairs;
            auto count=[&](int u,int v){
                if(!pairs.emplace(u,v).second)return;
                auto& a=trial.s.assets.at(u);auto& b=trial.s.assets.at(v);
                steps+=a.kind==1?distance(a.p,b.p):1;
                turns+=a.dir!=b.dir;
                tunnels+=a.kind==1;
            };
            for(auto& c:trial.s.circuits){
                if(c.network){
                    for(auto& e:trial.s.installed->passages.at(c.key).segments)count(e.from,e.to);
                }else for(size_t j=1;j<c.path.size();++j)count(c.path[j-1],c.path[j]);
            }
            auto metrics=transportMetrics(p,trial.s,audit.singleBeacons);
            ensure(metrics.at("steps")==steps&&metrics.at("turns")==turns&&metrics.at("underground_pairs")==tunnels,
                   "shared segment reported twice");
            auto installed=make_shared<InstalledNetwork>(*trial.s.installed);
            auto& shared=installed->links.at(2);
            ensure(!shared.empty(),"shared leg missing from installation");
            int tile=shared[shared.size()/2];
            // Two distinct side claims still exist. A mid-span swap is
            // impossible without an actual device that switches sides.
            for(auto& [_,pass]:installed->passages)pass.lanes.at(tile)^=1;
            trial.s.installed=installed;
            bool refused=false;
            try{review(p,trial.s,trial.wires);}
            catch(const runtime_error& e){refused=string_view(e.what())=="discontinuous network lane";}
            ensure(refused,"accepted a mid-span swap on a shared belt");
            bad.links[1].in=0;
            reject(bad,"two materials accepted on one side");
            bad=d.network;bad.devices.back().filter="mid";
            reject(bad,"separator routed each material to the wrong machine");
        }else if(parallel){
            bad.devices.clear();
            bad.links={{tracks[0],0,tracks[1],0,1}};
            reject(bad,"one low-tier lane carried the full parallel demand");
        }else if(tiers){
            bad.links.back().tier=1;
            reject(bad,"one slow leg carried the combined station flow");
        }else if(junctions.size()==2){
            bad.devices[1].p=bad.devices[0].p;
            reject(bad,"overlapping split and merge");
            bad=d.network;bad.links.erase(bad.links.begin()+3);
            reject(bad,"missing return to the common suffix");
        }else if(sites.size()==5){
            bad.links.erase(bad.links.begin()+1,bad.links.begin()+3);
            bad.links.push_back({~0,0,tracks[3],0});
            reject(bad,"lost local producer");
            bad=d.network;bad.links.push_back(bad.links[2]);
            reject(bad,"duplicated local producer");
        }else{
            if(ranges::count(sites,1,&Station::rate)==2&&d.network.links[3].from<0){
                auto pooled=d;
                pooled.network.pooled.insert("mid");
                pooled.network.devices.front().equalLoad=true;
                auto again=fixture.replay(pooled.decisions());
                ensure(again.code==built.code&&again.design!=built.design,
                       "a pooled equal-flow witness changed the physical installation");
                auto duties=[&](const J& layout){
                    set<string> kinds;
                    for(auto& path:layout.at("paths"))if(path.at("key")=="mid")
                        for(auto& item:path.at("services")){
                            ensure(splitters.contains(item.at("entity").get<int>()),"uninstalled service");
                            kinds.insert(str(item.at("kind")));
                        }
                    return kinds;
                };
                ensure(duties(built.layout)==set<string>{"merge","split"}&&
                       duties(again.layout)==set<string>{"merge","equal_split"},
                       "a numerical balance was confused with the selected service");
            }
            swap(bad.links[0].from,bad.links[0].to);
            reject(bad,"reversed distributor input");
            bad=d.network;bad.links.push_back({tracks[0],0,~0,2});
            reject(bad,"third distributor input");
            bad=d.network;bad.devices.front().priority=1;
            reject(bad,"priority displaced equal service");
        }
    };
    // A2. Each branch receives its own local injection before withdrawal.
    run("A2 branch supply",{{9,18,2},{26,13,1},{26,24,1},{41,13,-2},{41,24,-2}},{17},
        {{0,0,~0,0,2},{~0,0,1,0,1},{1,0,3,0,2},{~0,1,2,0,1},{2,0,4,0,2}},true);
    run("A1 four sockets",{{11,13,1},{11,24,1},{41,13,-1},{41,24,-1}},{25},
        {{0,0,~0,0,1},{1,0,~0,1,1},{~0,0,2,0,1},{~0,1,3,0,1}},true);
    run("A3 shared suffix",{{9,18,4},{26,13,-1},{26,24,-1},{44,18,-2}},{17,35},
        {{0,0,~0,0,4},{~0,0,1,0,2},{~0,1,2,0,2},{1,0,~1,0,1},{2,0,~1,1,1},{~1,0,3,0,2}});
    run("A5 parallel",{{10,18,10},{43,18,-10}},{18,34},
        {{0,0,~0,0,10,2},{~0,0,~1,0,5,1},{~0,1,~1,1,5,1},{~1,0,1,0,10,2}});
    run("A6 shared lanes",{{11,13,1},{11,24,1,"other"},{42,13,-1},{42,24,-1,"other"}},{20,33},
        {{0,0,~0,0,1},{1,0,~0,1,1},{~0,0,~1,0,1},{~1,0,2,0,1},{~1,1,3,0,1}});
    run("change lane partner",{{9,11,1},{9,26,1,"other"},{24,8,1,"third"},{46,11,-1},
        {26,29,-1,"other"},{46,26,-1,"third"}},{},{});
    run("shared withdrawal",{{10,13,2},{10,24,1,"other"},{26,18,-1},{44,13,-1},{44,24,-1,"other"}},
        {18,35},{{0,0,~0,0,2},{1,0,~0,1,1},{~0,0,~1,0,1},{~1,0,2,0,2},{2,0,3,0,1},{~1,1,4,0,1}});
    run("shared fork",{{9,12,2},{9,25,2,"other"},{42,6,-1},{42,24,-1},{42,13,-1,"other"},{42,31,-1,"other"}},
        {16,24,33,37},{{0,0,~0,0,2},{1,0,~0,1,2},{~0,0,~1,0,2},{~1,0,~2,0,2},{~1,1,~3,0,2},
        {~2,0,2,0,1},{~2,1,3,0,1},{~3,0,4,0,1},{~3,1,5,0,1}});
    run("local contact speed",{{10,18,5},{25,18,5},{43,18,-10}},{},
        {{0,0,1,0,5,1},{1,0,2,0,10,2}});
    run("metered merge",{{11,13,1},{11,24,1},{32,18,-1},{43,18,-1}},{21},
        {{0,0,~0,0,1},{1,0,~0,1,1},{~0,0,2,0,2},{2,0,3,0,1}},true);
    cout<<"junction search parents="<<opened<<" attempted="<<attempted<<" reviewed="<<reviewed<<'\n';
    ensure(opened&&attempted&&reviewed,"no port proposal reached real physical review");
}
