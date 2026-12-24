#pragma once
#include <fcc/model.hpp>
#include <optional>

namespace fcc {
// The same serialized request is used for search and deterministic reconstruction.
// Preserve the number types and round trip of previously exported plans.
string runPhysical(string_view request,const Progress* progress);
J invokePhysical(const J& ir,const J& devices,const J& options,bool replay,const Progress* progress=nullptr,
                 optional<size_t> contactLimit={},double contactUpper=1.);
}
