#include <fcc/compiler.hpp>
#include <fcc/language.hpp>
#include <iostream>

// Only the opt-in benchmark uses this entry point. Production static checks
// stay local. Rebuild from the signed design, never from a supplied layout.
int main(){
    try{
        fcc::LanguageScope language(fcc::Language::English);
        fcc::Compiler compiler({});
        fcc::Progress progress{[](auto){},[](bool,int){},{}};
        std::string raw{std::istreambuf_iterator<char>(std::cin),{}};
        auto result=compiler.verify(fcc::parse(raw),"static",progress);
        auto request=fcc::measurementContract(result);
        request.at("assessment")["mode"]="static";
        std::cout<<request.dump();
        return 0;
    }catch(const std::exception& e){
        std::cerr<<e.what()<<'\n';
        return 1;
    }
}
