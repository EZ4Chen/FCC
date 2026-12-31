#pragma once
#include <cstdlib>

namespace fcc {
// Process-wide differential test switch. Keep the same decomposition,
// trial limits and tie breaks while executing every cached computation.
inline bool reuseEnabled(){
    static const bool enabled=[]{
#ifdef _MSC_VER
        size_t length=0;
        return getenv_s(&length,nullptr,0,"FCC_TEST_DISABLE_REUSE")==0&&length==0;
#else
        return std::getenv("FCC_TEST_DISABLE_REUSE")==nullptr;
#endif
    }();
    return enabled;
}
}
