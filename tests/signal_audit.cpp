#include "assessment/signals.hpp"
#include <iostream>

// Feed the real, decoded export back into the checker without re-lowering it.
int main(){
    using namespace fcc;
    try{
        J doc;
        cin>>doc;
        auto& layout=doc.at("layout");
        for(auto& sample:doc.at("samples")){
            auto& bp=sample.at("blueprint");
            bool pass=true;
            try{
                auto result=signals::assess(layout.at("ir"),layout,bp.at("entities"),bp.at("wires"));
                if(sample.at("valid")==true)cout<<result.dump()<<'\n';
            }catch(const invalid_argument&){
                if(sample.at("valid")==true)throw;
                pass=false;
            }
            ensure(pass==sample.at("valid"),"unexpected audit result for "+str(sample.at("name")));
        }
    }catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
}
