#include <fcc/common.hpp>
#include <fstream>

namespace fcc {
string readFile(const fs::path& path){
    ifstream f(path,ios::binary|ios::ate);
    auto n=f.tellg();
    ensure(n>=0&&n<=streamoff(maxBytes),fcc::tr("无法读取文件或超过 64 MiB","File is unreadable or exceeds 64 MiB"));
    string s(size_t(n),'\0');
    f.seekg(0);f.read(s.data(),n);
    ensure(bool(f),fcc::tr("文件读取失败","Could not read file"));
    return s;
}
void saveFile(const fs::path& path,string_view raw){
    ofstream f(path,ios::binary);
    f.write(raw.data(),streamsize(raw.size()));f.close();
    ensure(bool(f),fcc::tr("写入失败","Could not write file"));
}
}
