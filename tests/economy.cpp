#include <fcc/economy.hpp>
#include <iostream>
#include <stdexcept>
using namespace fcc::economy;
namespace {
void expect(bool ok,const char* reason){if(!ok)throw std::runtime_error(reason);}

Json production(){
    auto doc=Json::parse(R"({
      "planet":"nauvis",
      "construction":{
        "placing":{
          "drill":{"name":"frame","count":2},
          "tower":{"name":"frame","count":1},
          "belt":{"name":"belt","count":1},
          "locked":{"name":"locked","count":1},
          "unseeded":{"name":"catalyst","count":1}
        },
        "processes":{
          "mine":{"inputs":{},"outputs":{"item/ore":1},"seconds":2,"device":"drill"},
          "cheap-elsewhere":{"inputs":{},"outputs":{"item/ore":100},"seconds":1,"worlds":{"other":true}},
          "oil":{"inputs":{},"outputs":{"fluid/oil":10},"seconds":1},
          "split":{"inputs":{"fluid/oil":10},"outputs":{"item/frame":1,"item/module":2}},
          "alternate":{"inputs":{"item/ore":3},"outputs":{"item/frame":1}},
          "belt":{"inputs":{"item/ore":1},"outputs":{"item/belt":2}},
          "loop":{"inputs":{"item/catalyst":1},"outputs":{"item/catalyst":2}},
          "conversion":{"inputs":{"item/frame":1},"outputs":{"fluid/oil":50}},
          "remote":{"inputs":{"item/ore":1},"outputs":{"item/locked":1},"worlds":{"other":true}}
        }
      }
    })");
    return doc;
}
void quote(){
    Book book(production());
    Json entities=Json::parse(R"([
       {"name":"drill"},
       {"name":"tower","items":[{"id":{"name":"module","quality":"normal"},
          "items":{"in_inventory":[{"inventory":4,"stack":0},{"inventory":4,"stack":1}]}}]},
       {"name":"belt"},
       {"name":"locked"},{"name":"unseeded"},{"name":"tower","quality":"rare"},{"name":"orphan"}
    ])");
    auto q=book.describe(entities,1);
    expect(q.at("total_us")==4000000,"full BOM, fractional crafts and joint products");
    expect(q.at("variable_us")==2000000,"fixed equipment must not dilute layout differences");
    expect(q.at("raw").at("fluid/oil")==30&&q.at("raw").at("item/ore")==0.5,"expansion boundary");
    expect(q.at("unpriced").size()==4,"unavailable, unreachable, quality and missing items");
    expect(q.at("sources").size()==2,"unavailable planet must not enter the quote");
    auto e=book.evaluate({{{"tower","normal",true},1},{{"module","normal"},3}});
    expect(e.us==1500000&&e.unknown.empty(),"expansion must use the entire load jointly");
    auto old=Book(Json::object()).describe(entities,1);
    expect(!old.at("captured").get<bool>()&&old.at("unpriced").size()==old.at("items").size(),
           "an absent catalog is not evidence of free equipment");
    auto swap=Json::parse(R"([{"from":{"name":"drill","quality":"normal"},
        "to":{"name":"belt","quality":"normal"},"count":1}])");
    auto one=Json::array({Json{{"name","belt"}}});
    expect(book.describe(one,0,swap).at("sizing_saved_us")==1000000,"wrong whole-bill equipment delta");
    swap[0]["from"]["quality"]="rare";
    expect(book.describe(one,0,swap).at("sizing_saved_us").is_null(),"assigned a price to an unknown quality");
    swap[0]["count"]=2;
    try{book.describe(one,0,swap);}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("an uninstalled device appeared in equipment savings");
}
void balance(){
    {
        // The current best arrival can change when another candidate is observed.
        Rank a{.1,.15,100,0},b{.12,.14,102,0},c{.6,.7,95,0};
        const auto upper=withDelivery(a,.2,.85);
        expect(b<upper&&c>upper,"a possible improvement was excluded or a proven loss was competitive");
        for(double reference:{0.,.03,.1,.2}){
            auto score=withDelivery(a,.2-reference,.85);
            expect(a<=score&&score<=upper,"invalid bound after a faster observation");
        }
        expect(withDelivery(a,0.,1.2)==a,"excess supply subsidized an unrelated loss");
    }
    {
        // No price book: extra physical work cannot be free. A small
        // increase can still win when it prevents a larger shortage.
        Candidate compact{80,{},80,0},longer=compact;
        compact.infrastructure=20;
        longer.infrastructure=30;
        auto fit=select({compact,longer}).balance;
        expect(!fit.priced()&&fit.report(longer).at("cost_loss").is_null()&&
               fit.rank(compact)==fit.rank(longer),"fabricated extraction price");
        auto base=withDelivery(fit.deliveryBase(compact,compact),0.,.75);
        expect(base<withDelivery(fit.deliveryBase(longer,compact),0.,1.),"discarded unpriced construction burden");
        longer.infrastructure=21;
        expect(base>withDelivery(fit.deliveryBase(longer,compact),0.,1.),"froze a more reliable alternative");
        Candidate wider=compact;
        wider.body=88;wider.infrastructure=10;
        expect(select({wider,compact}).winner==1&&fit.deliveryBase(wider,compact)==fit.rank(wider),
               "extra land was treated as a free way to save devices");
        compact.effort.us=200;longer.effort.us=100;
        auto priced=select({compact,longer});
        expect(priced.winner==1&&priced.balance.deliveryBase(longer,compact)==priced.balance.rank(longer),
               "counted placements twice with comparable prices");
    }
    std::vector<Candidate> points;
    for(auto [area,bill]:std::vector<std::pair<int,int>>{
        {6314,14013},{6474,13838},{6636,13429},{6720,13092},{7098,12376},{7100,12221},{7200,12051}})
        points.push_back({area,{bill,{}},area,0});
    auto choice=select(points);
    expect(choice.winner==3&&choice.frontier.size()==7,"minimax should retain the middle of the frontier");
    points.push_back({7300,{12200,"missing part"},7300,0});
    points.push_back(points[3]);
    choice=select(points);
    expect(choice.balance.priced()&&choice.winner==3&&choice.frontier.size()==7,
           "a dominated partial bill and duplicate cannot change selection");
    points.push_back({6720,{0,"missing part"},6720,0});
    choice=select(points);
    expect(!choice.balance.priced()&&choice.winner==0,"never treat an unknown price as free");
    expect(dominates(100,{20,"x"},100,{45,"x"}),"equal unknown purchases cancel");
    expect(!dominates(100,{20,"x"},100,{45,"y"}),"different unknown purchases cannot be ranked by subtotal");
    {
        std::vector<Candidate> flow={{100,{10,{}},110,0},{104,{11,{}},115,0},{106,{13,{}},118,0}};
        flow[0].holding=20;flow[1].holding=10;flow[2].holding=12;
        auto selected=select(flow);
        expect(selected.winner==0&&selected.frontier.size()==2&&selected.balance.holding==10,
               "inventory displaced a cheaper, smaller plant or was lost from the frontier");
        auto tied=flow;
        tied[1].body=tied[0].body;
        tied[1].effort=tied[0].effort;
        expect(select(tied).winner==1,"inventory was not used to settle an economic tie");
        tied[1].effort.us=11;
        expect(select(tied).winner==0,"fewer moving items justified a more expensive line");
        auto robust=flow;
        robust[0].exposure=.4;robust[1].exposure=.3;
        auto stable=select(robust);
        // The second and third choices both lose 30% on their worst
        // axis. Total loss is .44 versus .36 before the inventory tie.
        expect(stable.frontier.size()==3&&stable.winner==2&&stable.balance.exposure==0,
               "availability trade-off disappeared from the frontier");
        robust[1].exposure=.29;
        expect(select(robust).winner==1,"a lower peak loss did not change the recommendation");
        flow[1].effort.unknown="circuit";
        auto unpriced=select(flow);
        expect(unpriced.winner==0&&!unpriced.balance.priced(),"unknown circuit price displaced the compact plant");
        expect(unpriced.frontier==std::vector<size_t>{0,1},
               "unpriced selection lost the compact alternative");
    }
    points={{100,{10,{}},110,6,9},{150,{15,{}},200,5,8},{145,{15,{}},180,5,8},
            {100,{10,{}},110,6,8},{100,{10,{}},110,5,9}};
    choice=select(points);
    expect(choice.winner==4&&choice.frontier.size()==1,"equipment counts hid a smaller, cheaper installation");
    points.push_back({160,{6,{}},200,3,9});
    choice=select(points);
    expect(choice.winner==5&&choice.frontier.size()==2,"price the tradeoff between towers and machines");
    points={{145,{15,{}},180,5,8},{100,{10,{}},110,6,8}};
    expect(select(points).winner==1,"an extra shared tower can save both space and construction work");
    for(auto& v:points)v.effort={};
    expect(select(points).winner==0,"do not assume extra hardware costs nothing without a price book");
    points[0].infrastructure=95;
    points[1].infrastructure=50;
    points[0].effort={100,"module"};
    points[1].effort={500,"inserter"};
    choice=select(points);
    expect(!choice.balance.priced()&&choice.winner==1,"a tower saving eliminated a smaller plant using fewer belts");
    points[0].body=points[1].body;
    points[0].routes={80,4,3,0};
    points[1].routes={60,5,2,0};
    expect(select(points).winner==1,"the measured routes did not break a tie between unpriced layouts");
    for(auto& v:points)v.effort={10,{}};
    points[0].occupied=100;
    expect(select(points).winner==1,"an equal-price route was ranked by occupied area before measured length");
    std::reverse(points.begin(),points.end());
    expect(select(points).winner==0,"route ties depend on the arrival order");
}
void qualityPurchases(){
    std::map<std::string,int> levels{{"normal",0},{"rare",2},{"legendary",5}};
    auto make=[&](Bill parts){
        Effort work=Book(production()).evaluate(parts);
        work.record(parts,levels);
        return work;
    };
    auto plain=make({{{"belt","normal",true},3}});
    auto samePrice=plain;
    samePrice.record({{{"different-part","normal",true},1}},levels);
    expect(plain==samePrice,"part names changed an equal measured cost");
    auto rare=make({{{"belt","normal",true},2},{{"belt","rare",true},1}});
    auto premium=make({{{"belt","normal",true},1},{{"belt","legendary",true},2}});
    expect(plain.us>rare.us&&rare.us>premium.us&&!rare.comparable(premium),"lost actual unpriced items");
    expect(plain.fewerPremium(rare)&&rare.fewerPremium(premium)&&!premium.fewerPremium(rare),
           "grade savings were confused with missing prices");
    auto more=make({{{"belt","normal",true},4}});
    auto trade=make({{{"belt","rare",true},3}});
    expect(!more.fewerPremium(rare)&&!trade.fewerPremium(premium)&&!premium.fewerPremium(trade),
           "incomparable quality purchases were ranked");
    expect(select({{20,premium,20,0},{20,rare,20,0}}).winner==1,"higher grade won on its lower known subtotal");
    expect(select({{19,premium,20,0},{20,rare,20,0}}).winner==0,"quality erased a space tradeoff");
}
void materialUnits(){
    // One and a half extraction runs per part. Changing a fluid's unit
    // must leave both the physical balance and the optimum unchanged.
    for(double unit:{1.,1e-11,1e8}){
        auto ir=production();
        ir["construction"]["processes"]=Json::parse(R"({
          "source":{"inputs":{},"outputs":{"fluid/gas":2},"seconds":1},
          "mix":{"inputs":{"fluid/gas":3},"outputs":{"item/frame":1}}
        })");
        auto& processes=ir["construction"]["processes"];
        processes["source"]["outputs"]["fluid/gas"]=2*unit;
        processes["mix"]["inputs"]["fluid/gas"]=3*unit;
        auto result=Book(ir).evaluate({{{"tower","normal",true},301}});
        expect(result.unknown.empty()&&result.us==451500000,"material units changed the acquisition objective");
    }
}
void tradeoffs(){
    // The C/D pair alone favors D. The complete four-point frontier
    // from the priced inserter plant always favors C.
    std::vector<Candidate> points{{270,{1647147863,{}},270,0},{280,{1555147863,{}},280,0},
                                  {286,{1452147863,{}},286,0},{300,{1373147863,{}},300,0}};
    expect(select({points[2],points[3]}).winner==1,"changed the final balance objective");
    int orders=0;
    do{
        std::vector<Candidate> kept;
        auto costs=[](const Candidate& v){return std::tie(v.body,v.effort);};
        for(auto& v:points)if(admit(kept,v,costs))kept.push_back(v);
        auto chosen=select(kept);
        expect(chosen.frontier.size()==4&&kept.at(chosen.winner).body==286,"local ordering discarded a tradeoff");
        ++orders;
    }while(std::ranges::next_permutation(points,{},&Candidate::body).found);
    expect(orders==24,"incomplete candidate order check");
}
}
int main(){
    try{quote();materialUnits();balance();qualityPurchases();tradeoffs();}
    catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
