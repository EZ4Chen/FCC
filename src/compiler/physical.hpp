#pragma once
#include <fcc/model.hpp>

namespace fcc {
namespace assessment::timing {struct Observations;}
// The same serialized request is used for search and deterministic reconstruction.
// Preserve the number types and round trip of previously exported plans.
string runPhysical(string_view request,const Progress* progress,assessment::timing::Observations* observations=nullptr);
J invokePhysical(const J& ir,const J& devices,const J& options,bool replay,const Progress* progress=nullptr,
                 assessment::timing::Observations* observations=nullptr,const J* signedPlacement=nullptr);
}
