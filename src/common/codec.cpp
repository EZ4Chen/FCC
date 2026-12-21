#include <fcc/common.hpp>
#include <charconv>
#include <cppcodec/base64_rfc4648.hpp>
#include <picosha2.h>
#include <zlib.h>

namespace fcc {
unsigned checksum(string_view raw){
    return unsigned(adler32(1,reinterpret_cast<const Bytef*>(raw.data()),uInt(raw.size())));
}
string encode(string_view raw){
    ensure(raw.size()<=maxBytes,fcc::tr("数据超过 64 MiB","Data exceeds 64 MiB"));
    uLongf size=compressBound(uLong(raw.size()));
    vector<uint8_t> buf(size);
    ensure(compress2(buf.data(),&size,reinterpret_cast<const Bytef*>(raw.data()),
                     uLong(raw.size()),Z_DEFAULT_COMPRESSION)==Z_OK,fcc::tr("压缩失败","Compression failed"));
    return cppcodec::base64_rfc4648::encode(buf.data(),size);
}
string decode(string_view text){
    ensure(!text.empty()&&text.size()%4==0&&text.size()<=maxEncoded,fcc::tr("传输长度无效","Invalid transfer length"));
    vector<uint8_t> bytes;
    try{
        bytes=cppcodec::base64_rfc4648::decode(text.data(),text.size());
    }catch(const cppcodec::parse_error&){
        throw invalid_argument(fcc::tr("无效的 Base64","Invalid Base64"));
    }
    z_stream z{};
    ensure(inflateInit(&z)==Z_OK,fcc::tr("解压器不可用","Decompressor unavailable"));
    struct Guard{z_stream& stream;~Guard(){inflateEnd(&stream);}} guard{z};
    z.next_in=bytes.data();z.avail_in=uInt(bytes.size());
    string output;
    while(true){
        constexpr size_t block=65536;
        size_t used=output.size();
        ensure(used<maxBytes,fcc::tr("解压后超过 64 MiB","Decompressed data exceeds 64 MiB"));
        output.resize(used+block);
        z.next_out=reinterpret_cast<Bytef*>(output.data()+used);
        z.avail_out=block;
        int status=inflate(&z,Z_NO_FLUSH);
        output.resize(used+block-z.avail_out);
        if(status==Z_STREAM_END&&z.avail_in==0)return output;
        ensure(status==Z_OK,fcc::tr("压缩数据不完整","Compressed data is incomplete"));
    }
}
string sha256(string_view text){
    return picosha2::hash256_hex_string(text.begin(),text.end());
}
J parse(string_view raw){
    ensure(!raw.empty()&&raw.size()<=maxBytes,fcc::tr("JSON 为空或超过 64 MiB","JSON is empty or exceeds 64 MiB"));
    return J::parse(raw,[](int depth,J::parse_event_t,J&){
        ensure(depth<=128,fcc::tr("JSON 嵌套过深","JSON nesting too deep"));
        return true;
    });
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
        ensure(isfinite(x),fcc::tr("非有限小数","Non-finite decimal"));
        char a[64];
        auto sci=to_chars(a,a+sizeof(a),x,chars_format::scientific);
        auto pos=find(a,sci.ptr,'e');
        ensure(sci.ec==errc()&&pos!=sci.ptr,fcc::tr("无法编码数字","Could not encode number"));
        int power=0;
        from_chars(pos+2,sci.ptr,power);
        if(pos[1]=='-')power=-power;
        if(power < -4 || power >= 16)s.append(a,sci.ptr);
        else{
            // Use exactly the significant digits of the shortest round trip.
            int precision=max(0,int(pos-a)-(signbit(x)?1:0)-2);
            int decimals=max(0,precision-power);
            auto fixed=to_chars(a,a+sizeof(a),x,chars_format::fixed,decimals);
            ensure(fixed.ec==errc(),fcc::tr("无法编码小数","Could not encode decimal"));
            s.append(a,fixed.ptr);
            if(!decimals)s+=".0";
        }
    }else s+=v.dump();
}
string canonical(const J& v){string text;writeValue(text,v);return text;}
string digest(const J& v){return sha256(canonical(v));}
}
