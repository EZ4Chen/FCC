# Byte arrays preserve UTF-8, line endings and binary payloads on all hosts.
cmake_minimum_required(VERSION 3.24)
set(source [=[#include <fcc/language.hpp>
#include <stdexcept>

namespace fcc {
std::string_view resource(std::string_view name){
]=])
foreach(path IN LISTS ASSETS)
  get_filename_component(name "${path}" NAME)
  if(path STREQUAL "${ZLIB}/LICENSE")
    set(name "LICENSE-zlib")
  endif()
  string(MAKE_C_IDENTIFIER "FCC_${name}" key)
  string(TOUPPER "${key}" key)
  if(key IN_LIST keys)
    message(FATAL_ERROR "Duplicate resource name: ${key}")
  endif()
  list(APPEND keys "${key}")
  file(READ "${path}" bytes HEX)
  if(bytes STREQUAL "")
    message(FATAL_ERROR "Empty resource: ${path}")
  endif()
  string(REGEX REPLACE "(..)" "0x\\1," bytes "${bytes}")
  string(REPEAT "0x..," 32 line)
  string(REGEX REPLACE "(${line})" "\\1\n" bytes "${bytes}")
  string(APPEND source "    if(name==\"${key}\"){\n        static const unsigned char data[]={\n${bytes}\n        };\n        return {reinterpret_cast<const char*>(data),sizeof(data)};\n    }\n")
endforeach()
string(APPEND source [=[
    throw std::invalid_argument(tr("缺少内置资源，请重新下载 FactoryCC","Embedded resource missing. Download FactoryCC again"));
}
}
]=])
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT "${source}" @ONLY NEWLINE_STYLE LF)
