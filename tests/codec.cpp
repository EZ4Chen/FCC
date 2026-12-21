#include <fcc/common.hpp>
#include <iostream>

int main(){
    using namespace fcc;
    try{
        // Reference bytes from an independent zlib / RFC 4648 encoder. Include
        // NUL, a high byte, and UTF-8 to catch signed char and length errors.
        const string raw="\x00\xff" "FCC\n蓝图"s;
        const string packed="eJxj+O/m7Mz1YvLcp7P3AQAh3AYs";
        ensure(encode(raw)==packed&&decode(packed)==raw,"wire format changed");
        ensure(checksum(raw)==568067628,"checksum changed");
        ensure(sha256(raw)=="0c6842d07101a9cadca517f459961dcadb2e3e03350d47848852c80c44203f79","digest changed");
        for(auto& invalid:vector<string>{"", "!!!!", "====", "eJxj", packed+"AAAA", packed+"="}){
            bool rejected=false;
            try{decode(invalid);}catch(const invalid_argument&){rejected=true;}
            ensure(rejected,"invalid transfer accepted");
        }
        ensure(canonical(J{{"z",1.0},{"a",-0.125}})==R"({"a":-0.125,"z":1.0})","signed document encoding changed");
        auto key=id();
        ensure(key.size()==32&&key.find_first_not_of("0123456789abcdef")==string::npos&&key!=id(),"session ID");
        ensure(parse(resource("FCC_HARDWARE_BASE_JSON")).is_object(),"missing hardware");
        return 0;
    }catch(const exception& e){cerr<<e.what()<<'\n';return 1;}
}
