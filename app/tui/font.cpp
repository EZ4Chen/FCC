#include "service.hpp"
#include <zlib.h>

namespace fcc {
string pixelFont(){
    auto data=resource("FCC_PIXEL_GZ");
    z_stream stream{};
    ensure(inflateInit2(&stream,MAX_WBITS+16)==Z_OK,"Unable to initialize gzip");
    struct End {z_stream& s;~End(){inflateEnd(&s);}} cleanup{stream};
    stream.next_in=reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
    stream.avail_in=uInt(data.size());
    string result;
    int code;
    do{
        auto start=result.size();
        constexpr size_t block=65536;
        ensure(start<maxBytes,"Oversized embedded font");
        result.resize(start+block);
        stream.next_out=reinterpret_cast<Bytef*>(result.data()+start);
        stream.avail_out=block;
        code=inflate(&stream,Z_NO_FLUSH);
        result.resize(start+block-stream.avail_out);
    }while(code==Z_OK);
    ensure(code==Z_STREAM_END&&!stream.avail_in&&
           sha256(result)=="31fc0fc4c7dd0250934e9e000d0c3d64958153d0308737adaf4bae09ac493537",
           tr("内置字体校验失败，请重新下载。","The bundled font is damaged. Download FactoryCC again."));
    return result;
}

// The user chooses a folder. Never install or change a system font or a
// terminal's default profile. Repeating an identical export is harmless.
void exportFont(const fs::path& folder){
    fs::create_directories(folder);
    auto write=[&](const char* name,string_view bytes){
        auto file=folder/name;
        auto current=fs::symlink_status(file);
        if(!fs::exists(current))saveFile(file,bytes);
        else ensure(fs::is_regular_file(current)&&readFile(file)==bytes,
            tr("该文件夹已有不同内容，请选择新目录。","This folder contains different files. Choose an empty folder."));
    };
    write("fusion-pixel-12px-monospaced-zh_hans.ttf",pixelFont());
    write("LICENSE-pixel.txt",resource("FCC_LICENSE_PIXEL"));
    write("wezterm.lua",R"(local wezterm = require 'wezterm'
return {
  font_dirs = {wezterm.config_dir},
  font_locator = 'ConfigDirsOnly',
  font = wezterm.font('Fusion Pixel 12px Mono zh-Hans'),
  font_size = 18.0,
  freetype_load_target = 'Mono',
  initial_cols = 100, initial_rows = 30,
}
)");
}
} // namespace fcc
