#pragma once
#include <fcc/model.hpp>
#include <fcc_version.h>

namespace fcc {
inline J buildInfo(){
    return {{"version",FCC_VERSION},{"release",FCC_RELEASE},{"build",FCC_BUILD},{"commit",FCC_COMMIT}};
}
}
