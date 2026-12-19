#include "routing/mixture.hpp"
#include "routing/lanes.hpp"
#include <stdexcept>

using namespace physical;
void check(bool ok){if(!ok)throw std::runtime_error("mixed transport invariant");}
int main(){
    for(int mask=0;mask<32;++mask){
        std::vector<DepositLoad> rows;
        for(int i=0;i<5;++i){
            double q=8-i;
            rows.push_back(mask&(1<<i)?DepositLoad{0,q,true}:DepositLoad{q,0,true});
        }
        auto plan=depositDirections(rows,15,1.e-6);
        check(plan.has_value());
        double left=0;
        for(int i=0;i<5;++i)left+=(*plan)[i]?rows[i].right:rows[i].left;
        check(left==15);
    }
    auto locked=depositDirections({{9,1,false},{2,2,true},{7,1,true}},11,1.e-6);
    check(!locked); // even the lighter side of the third row exceeds 11
    locked=depositDirections({{9,1,false},{2,2,true},{7,1,true}},12,1.e-6);
    check(locked&&!(*locked)[0]&&(*locked)[2]);
    SortKey a{"gear","normal"},b{"ore","normal"},rare{"gear","rare"};
    Mixture mix;
    mix.add(a,0,12);mix.add(rare,1,1);mix.add(b,0,20,2);
    check(mix.fits(45)&&mix.peak()==22&&mix.rate({"gear",{}})==13);
    Mixture other;
    other.add(a,0,1);mix.merge(other);
    check(!mix.fits(45)); // 24 occupied slots/s in total, 23 on just one lane
    auto out=mix.extract(a);
    check(mix.fits(45)&&mix.rate(a)==0&&mix.rate(rare)==1&&out.rate(a)==13);
    out.merge(mix);
    check(out.extract({"gear",{}}).rate(rare)==1&&out.cargo.size()==1&&out.rate(b)==20);
    CollectionRow row;
    Mixture products;
    products.add(a,0,.55);products.add(b,0,1.1);
    for(int i=0;i<26;++i)check(row.add(i,products,{{"feed",2.5}},45,45,32));
    check(!row.add(26,products,{{"feed",2.5}},45,45,32));
    check(row.devices[0].size()==13&&row.devices[1].size()==13&&row.output.peak()<22.5);
    CollectionRow limited;
    for(int i=0;i<4;++i)check(limited.add(i,products,{{"feed",6}},15,45,8));
    check(!limited.add(4,products,{{"feed",6}},15,45,8));
    CollectionRow left,right;
    for(auto line:{&left,&right}){
        line->output.add(a,0,9);
        line->output.add(b,0,5);
        line->output.add(rare,1,2);
    }
    auto stages=sortingPlan({left,right},{a,b,rare},45,true);
    check(stages.size()==3&&stages[0].cuts.size()==2&&stages[1].cuts.size()==1&&
          stages[1].cuts[0].join==1&&stages[2].last);
    check(sortingPlan({left,right},{a,b},45,true).empty());
    check(sortingPlan({left,right},{a,b,rare},45,false)[1].cuts.size()==2);
}
