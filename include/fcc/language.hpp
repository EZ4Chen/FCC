#pragma once
#include <format>
#include <string_view>
#include <utility>

namespace fcc {
enum class Language { Chinese, English };

// Only presentation depends on this value. Each request and each worker
// scopes it independently, including when a pool thread is reused.
inline thread_local Language language=Language::Chinese;
struct LanguageScope {
    const Language previous;
    explicit LanguageScope(Language value):previous(std::exchange(language,value)){}
    LanguageScope(const LanguageScope&)=delete;
    ~LanguageScope(){language=previous;}
};
inline Language clientLanguage(std::string_view locale){
    return locale.empty()||locale.starts_with("zh")||locale.starts_with("ZH")
        ?Language::Chinese:Language::English;
}
template<class Char> const Char* tr(const Char* zh,const Char* en){
    return language==Language::Chinese?zh:en;
}
template<class... Args>
std::string localizedFormat(std::format_string<Args...> zh,std::format_string<Args...> en,Args&&... args){
    return std::format(language==Language::Chinese?zh:en,std::forward<Args>(args)...);
}
}
