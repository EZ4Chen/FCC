#include <fcc/model.hpp>
#include <windows.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <charconv>
#include <zlib.h>

namespace fcc {
string_view resource(const wchar_t* name){
    auto entry=FindResourceW(nullptr,name,RT_RCDATA);
    if(!entry)throw invalid_argument("缺少内置资源，请重新下载 FactoryCC");
    auto handle=LoadResource(nullptr,entry);
    if(!handle)throw invalid_argument("加载内置资源失败");
    auto data=static_cast<const char*>(LockResource(handle));
    auto size=SizeofResource(nullptr,entry);
    if(!data||!size)throw invalid_argument("读取内置资源失败");
    return {data,size};
}
string readFile(const fs::path& path){
    ifstream f(path,ios::binary|ios::ate);
    auto n=f.tellg();
    ensure(n>=0&&n<=streamoff(maxBytes),"无法读取文件或超过 64 MiB");
    string s(size_t(n),'\0');
    f.seekg(0);f.read(s.data(),n);
    ensure(bool(f),"文件读取失败");
    return s;
}
void saveFile(const fs::path& path,string_view raw){
    ofstream f(path,ios::binary);
    f.write(raw.data(),streamsize(raw.size()));f.close();
    ensure(bool(f),"写入失败");
}
J parse(string_view raw){
    ensure(!raw.empty()&&raw.size()<=maxBytes,"JSON 为空或超过 64 MiB");
    return J::parse(raw,[](int depth,J::parse_event_t,J&){
        ensure(depth<=128,"JSON 嵌套过深");
        return true;
    });
}
unsigned checksum(string_view raw){
    return unsigned(adler32(1,reinterpret_cast<const Bytef*>(raw.data()),uInt(raw.size())));
}
string encode(string_view raw){
    ensure(raw.size()<=maxBytes,"数据超过 64 MiB");
    uLongf size=compressBound(uLong(raw.size()));
    vector<BYTE> buf(size);
    ensure(compress2(buf.data(),&size,reinterpret_cast<const Bytef*>(raw.data()),
                     uLong(raw.size()),Z_DEFAULT_COMPRESSION)==Z_OK,"压缩失败");
    DWORD count=0;
    constexpr DWORD flags=CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
    ensure(CryptBinaryToStringA(buf.data(),DWORD(size),flags,nullptr,&count)!=0,"编码失败");
    string result(count,'\0');
    ensure(CryptBinaryToStringA(buf.data(),DWORD(size),flags,result.data(),&count)!=0,"编码失败");
    result.resize(count);
    return result;
}
string decode(string_view text){
    ensure(!text.empty()&&text.size()%4==0&&text.size()<=maxEncoded,"传输长度无效");
    DWORD length=DWORD(text.size());
    vector<BYTE> bytes(length);
    ensure(CryptStringToBinaryA(text.data(),length,CRYPT_STRING_BASE64|CRYPT_STRING_STRICT,
            bytes.data(),&length,nullptr,nullptr)!=0,"无效的 Base64");
    z_stream z{};
    ensure(inflateInit(&z)==Z_OK,"解压器不可用");
    struct Guard{z_stream& stream;~Guard(){inflateEnd(&stream);}} guard{z};
    z.next_in=bytes.data();z.avail_in=length;
    string output;
    while(true){
        constexpr size_t block=65536;
        size_t used=output.size();
        ensure(used<maxBytes,"解压后超过 64 MiB");
        output.resize(used+block);
        z.next_out=reinterpret_cast<Bytef*>(output.data()+used);
        z.avail_out=block;
        int status=inflate(&z,Z_NO_FLUSH);
        output.resize(used+block-z.avail_out);
        if(status==Z_STREAM_END&&z.avail_in==0)return output;
        ensure(status==Z_OK,"压缩数据不完整");
    }
}
static string hexString(const unsigned char* bytes,size_t n){
    constexpr char digits[]="0123456789abcdef";
    string s(2*n,'0');
    for(size_t i=0;i<n;i++){s[2*i]=digits[bytes[i]>>4];s[2*i+1]=digits[bytes[i]&15];}
    return s;
}
string id(){
    unsigned char bytes[16];
    ensure(BCryptGenRandom(nullptr,bytes,sizeof(bytes),BCRYPT_USE_SYSTEM_PREFERRED_RNG)>=0,"会话编号生成失败");
    return hexString(bytes,sizeof(bytes));
}
// Synthesis v1 signs sorted UTF-8 JSON. Keep the representation of floating
// point numbers independent of the JSON library's choice of exponent cutoffs.
static void writeValue(string& s,const J& v){
    if(v.is_array()||v.is_object()){
        const bool map=v.is_object();
        s+=map?'{':'[';
        bool first=true;
        for(auto& [key,val]:v.items()){
            if(!first)s+=',';
            first=false;
            if(map){s+=J(key).dump();s+=':';}
            writeValue(s,val);
        }
        s+=map?'}':']';
    }else if(v.is_number_float()){
        double x=v.get<double>();
        ensure(isfinite(x),"非有限小数");
        char a[64];
        auto sci=to_chars(a,a+sizeof(a),x,chars_format::scientific);
        auto pos=find(a,sci.ptr,'e');
        ensure(sci.ec==errc()&&pos!=sci.ptr,"无法编码数字");
        int power=0;
        from_chars(pos+2,sci.ptr,power);
        if(pos[1]=='-')power=-power;
        if(power < -4 || power >= 16)s.append(a,sci.ptr);
        else{
            // Use exactly the significant digits of the shortest round trip.
            int precision=max(0,int(pos-a)-(signbit(x)?1:0)-2);
            int decimals=max(0,precision-power);
            auto fixed=to_chars(a,a+sizeof(a),x,chars_format::fixed,decimals);
            ensure(fixed.ec==errc(),"无法编码小数");
            s.append(a,fixed.ptr);
            if(!decimals)s+=".0";
        }
    }else s+=v.dump();
}
string canonical(const J& v){string text;writeValue(text,v);return text;}
string sha256(string_view text){
    UCHAR output[32]{};
    ensure(BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,reinterpret_cast<PUCHAR>(const_cast<char*>(text.data())),
                      ULONG(text.size()),output,sizeof(output))>=0,"计算 SHA-256 失败");
    return hexString(output,sizeof(output));
}
string digest(const J& v){return sha256(canonical(v));}
}
