#pragma once
#include <fcc/language.hpp>
#include <stdexcept>
#include <stop_token>

namespace fcc {
// Cancellation must never become a failed route or an infeasibility proof.
struct Cancelled final : std::runtime_error {
    Cancelled():runtime_error(tr("编译已取消","Compilation cancelled")){}
};
inline void checkStop(const std::stop_token& stop){
    if(stop.stop_requested())throw Cancelled{};
}
}
