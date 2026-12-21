#pragma once
#include <fcc/common.hpp>
#include <optional>

namespace fcc::platform {
// No game-supplied paths or arguments. Only this isolated child group may be cancelled.
// No exit status means the deadline expired and the group has stopped.
std::optional<int> runMeasurement(const fs::path& root,const fs::path& folder,
                                  stop_token stop,Clock::time_point deadline);
}
