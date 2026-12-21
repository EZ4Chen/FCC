#include <fcc/common.hpp>
#include <windows.h>
#include <bcrypt.h>

namespace fcc {
static string hexString(const unsigned char* bytes,size_t n){
    constexpr char digits[]="0123456789abcdef";
    string s(2*n,'0');
    for(size_t i=0;i<n;i++){s[2*i]=digits[bytes[i]>>4];s[2*i+1]=digits[bytes[i]&15];}
    return s;
}
string id(){
    unsigned char bytes[16];
    ensure(BCryptGenRandom(nullptr,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0,fcc::tr("会话编号生成失败","Could not generate session ID"));
    return hexString(bytes,sizeof(bytes));
}
}
