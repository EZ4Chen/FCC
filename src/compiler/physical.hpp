#pragma once
#include <fcc/model.hpp>

namespace fcc {
// Both search and deterministic reconstruction cross the same DLL boundary.
J invokePhysical(const J& ir,const J& devices,const J& options,bool replay,const Progress* progress=nullptr);
}
