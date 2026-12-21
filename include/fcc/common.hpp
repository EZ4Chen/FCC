#pragma once
#include <fcc/language.hpp>
#include <nlohmann/json.hpp>
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <string_view>
#include <utility>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <stop_token>
#include <unordered_map>
#include <vector>

namespace fcc {
using namespace std;
namespace fs = std::filesystem;
using J = nlohmann::json;
using Clock = chrono::steady_clock;
constexpr size_t maxBytes = 64u << 20;
constexpr size_t maxEncoded = 16u << 20;
constexpr size_t pageSize = 3584;
constexpr int protocol = 1;
inline double elapsed(Clock::time_point t){
    return round(chrono::duration<double,milli>(Clock::now()-t).count()*1000.)/1000.;
}
inline void ensure(bool valid,const string& error){if(!valid)throw invalid_argument(error);}
inline bool one(const string& s,initializer_list<string_view> values){
    return ranges::find(values,string_view(s))!=values.end();
}
inline string str(const J& v){return v.get<string>();}
string readFile(const fs::path& path);
string_view resource(string_view name);
string sha256(string_view bytes);
void saveFile(const fs::path& path,string_view raw);
J parse(string_view raw);
string encode(string_view raw);
string decode(string_view packed);
unsigned checksum(string_view raw);
string id();
string canonical(const J& v);
string digest(const J& v);
} // namespace fcc
