#pragma once
#include <array>
#include <charconv>
#include <optional>
#include <string_view>

namespace fcc {
using Version=std::array<unsigned,3>;

inline std::optional<Version> parseRelease(std::string_view text){
    Version v{};
    if(text.empty()||text.size()>32)return {};
    const auto end=text.data()+text.size();
    auto p=text.data();
    for(size_t i=0;i<v.size();++i){
        auto [next,ec]=std::from_chars(p,end,v[i]);
        if(ec!=std::errc{}||(next-p>1&&*p=='0'))return {};
        if(i+1==v.size()){
            if(next!=end)return {};
        }else{
            if(next==end||*next!='.')return {};
            p=next+1;
        }
    }
    return v;
}
inline bool validBuild(std::string_view text){
    const auto dash=text.find('-');
    if(dash==text.npos||!parseRelease(text.substr(0,dash)))return false;
    const auto suffix=text.substr(dash+1);
    return suffix.size()==16&&suffix.find_first_not_of("0123456789abcdef")==suffix.npos;
}
} // namespace fcc
