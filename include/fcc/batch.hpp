#pragma once
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace fcc::service {
// One action fires serially, after ALL its predecessors. The minimum
// and maximum are measured from the LAST predecessor, not a nominal cycle.
// No finite maximum means no independently certified progress.
using Tick = std::uint64_t;
struct Action {
    Tick minimum;
    std::optional<Tick> maximum;
    Tick firstNotBefore=0;
};
struct Inventory {
    std::size_t writer,reader;
    Tick give,take,initial;
    std::optional<Tick> capacity; // absent omits reverse space constraints
};
struct Occurrence {
    // A missing earliest time after a complete expansion denotes an
    // unsatisfied necessary precedence cycle, possibly upstream.
    std::optional<Tick> earliest,latest;
};
struct Prefix {
    std::vector<std::vector<Occurrence>> events; // zero-based, rank one first
    std::size_t work=0;
    bool truncated=false;
};
struct CountBounds {
    std::size_t lower{};
    std::optional<std::size_t> upper;
};
// One work unit per event or predecessor inspected. Truncation cannot
// establish a cycle. Partial graphs are never returned as certificates.
Prefix propagate(const std::vector<Action>&,const std::vector<Inventory>&,
                 const std::vector<std::size_t>& ranks,std::size_t workLimit);
std::size_t workForBytes(std::size_t bytes);
// Number of events in (start,end]. A finite prefix may prove only a lower
// bound if its last event could already have occurred by the horizon.
CountBounds counts(const Prefix&,std::size_t actor,Tick start,Tick end);
Tick required(Tick rank,Tick take,Tick initial,Tick give);
bool sustainableInIsolation(const Inventory&);
} // namespace fcc::service
