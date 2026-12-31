#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace fcc::service::competition {
using Units=std::uint64_t;
struct Interval {
    Units low{};
    std::optional<Units> high; // absent means no proven finite bound
};
// Coordinate projections of a box intersected with one common total.
std::vector<Interval> share(Interval total,const std::vector<Interval>& bounds);

struct Range {
    Units low{},high{};
};
// Cells use hand * materials + material. An arm can hold just one material.
// A pulse says how many items left the source and where hand counts fell.
// It contains neither the pickup identities nor individual release amounts.
struct Pulse {
    Units tick;
    std::size_t material;
    Units taken;
    std::vector<std::size_t> dropping;
};
struct Demand {
    std::vector<std::size_t> cells;
    std::optional<Units> minimum; // comparison on combined releases only
};
struct Problem {
    std::size_t materials{};
    std::vector<Units> limit,initial;
    std::vector<Pulse> pulses; // strictly increasing ticks per material
    std::vector<Demand> receivers;
};
enum class Joint { NoRequirement, All, Some, None, Unknown };
struct Result {
    std::vector<Interval> pooled; // pickups, ignoring the order of drops
    std::vector<Range> picked,released,received;
    Joint joint=Joint::NoRequirement;
    std::size_t peakStates{},work{};
    bool truncated=false;
};
// All conclusions are relative to the given pulses. The independent work
// allowance is shared by diagnostic calls, never by the layout solver.
struct Budget {
    std::size_t work;        // shared units of state and label processing
    std::size_t bytes;       // per-store working-set estimate
};
Result solve(const Problem&,Budget&);
} // namespace fcc::service::competition
