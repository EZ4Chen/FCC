#pragma once
#include "service.hpp"

namespace fcc {
string utf8(const wstring& text);
int install(const fs::path& source,bool silent);
}
