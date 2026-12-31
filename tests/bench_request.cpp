#include <fcc/compiler.hpp>
#include <fcc/language.hpp>
#include <iostream>
#include "../src/compiler/assessment/natural.hpp"

// Only the opt-in benchmark uses this entry point. Production static checks
// stay local. Rebuild from the signed design, never from a supplied layout.
int main(int argc,char** argv){
    try{
        fcc::LanguageScope language(fcc::Language::English);
        fcc::Compiler compiler({});
        fcc::Progress progress{[](auto){},[](bool,int){},{}};
        std::string raw{std::istreambuf_iterator<char>(std::cin),{}};
        bool probe=argc==2&&std::string_view(argv[1])=="--natural";
        auto input=fcc::parse(raw);
        auto result=compiler.verify(probe?input.at("design"):input,"static",progress);
        if(probe){
            auto forecast=fcc::assessment::natural(result.layout,input.at("scenario"),true);
            std::cout<<fcc::J{{"forecast",forecast},{"request",fcc::measurementContract(result)},
                {"summary",result.summary.at("service_analysis").at("natural")}}.dump();
            return 0;
        }
        auto request=fcc::measurementContract(result);
        request.at("assessment")["mode"]="static";
        std::cout<<request.dump();
        return 0;
    }catch(const std::exception& e){
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
