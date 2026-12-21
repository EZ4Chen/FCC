#include <fcc/common.hpp>
#include <sys/random.h>
#include <unistd.h>

namespace fcc {
string id(){
    unsigned char bytes[16];
    ensure(getentropy(bytes,sizeof(bytes))==0,tr("会话编号生成失败","Could not generate session ID"));
    constexpr string_view digits="0123456789abcdef";
    string result;
    result.reserve(2*sizeof(bytes));
    for(auto byte:bytes){
        result+=digits[byte>>4];
        result+=digits[byte&15];
    }
    return result;
}
}
