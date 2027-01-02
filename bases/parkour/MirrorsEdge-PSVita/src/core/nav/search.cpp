#include "core/nav/navigation.h"

#include <algorithm>
#include <tuple>

namespace amr::nav {
namespace {

// Quantize graph positions to 1/64 uu. With the decoder's coordinate limit,
// all three squared differences and their sum fit in 64 bits.
int64_t fixed(float x) { return int64_t(double(x) * 64.0); }

uint64_t distance_units(Vec3 a, Vec3 b) {
    const int64_t x = fixed(a.x) - fixed(b.x), y = fixed(a.y) - fixed(b.y),
                  z = fixed(a.z) - fixed(b.z);
    uint64_t remainder = uint64_t(x * x) + uint64_t(y * y) + uint64_t(z * z);
    uint64_t root = 0;
    for (uint64_t bit = uint64_t(1) << 62; bit; bit >>= 2) {
        if (remainder >= root + bit) {
            remainder -= root + bit;
            root = (root >> 1) + bit;
        } else {
            root >>= 1;
        }
    }
    return root;
}

} // namespace

bool AStar::Candidate::operator<(const Candidate& other) const {
    // std::push_heap is a max-heap. Lower f, then lower node ID wins.
    return std::tie(priority, node) > std::tie(other.priority, other.node);
}

void AStar::push(uint32_t node, uint64_t cost, uint64_t estimate) {
    frontier_.push_back({cost + estimate, cost, node});
    std::push_heap(frontier_.begin(), frontier_.end());
}

void AStar::begin(const Graph& graph, uint32_t from, uint32_t to) {
    goal_ = to;
    expansions_ = 0;
    visits_.clear();
    frontier_.clear();
    path_.clear();
    status_ = SearchStatus::unreachable;
    if (from >= graph.nodes.size() || to >= graph.nodes.size()) return;

    visits_.assign(graph.nodes.size(), {UINT64_MAX, kInvalid});
    visits_[from].cost = 0;
    push(from, 0, 0);
    status_ = SearchStatus::waiting;
}

SearchStatus AStar::advance(const Graph& graph, const Mesh* mesh, uint32_t budget) {
    if (status_ != SearchStatus::waiting) return status_;
    while (budget && !frontier_.empty()) {
        std::pop_heap(frontier_.begin(), frontier_.end());
        const Candidate best = frontier_.back();
        frontier_.pop_back();
        if (visits_[best.node].cost != best.cost) continue;

        --budget;
        ++expansions_;
        if (best.node == goal_) {
            for (uint32_t i = goal_; i != kInvalid; i = visits_[i].parent) path_.push_back(i);
            std::reverse(path_.begin(), path_.end());
            return status_ = SearchStatus::found;
        }

        const Vec3 from = graph.nodes[best.node];
        for (uint32_t edge = graph.offsets[best.node]; edge < graph.offsets[best.node + 1]; ++edge) {
            const uint32_t node = graph.targets[edge];
            const Vec3 to = graph.nodes[node];
            // A strict upper bound for edge length and a lower bound for
            // remaining distance keep the integer Euclidean heuristic consistent.
            const uint64_t cost = best.cost + 1 + distance_units(from, to);
            if (cost >= visits_[node].cost) continue;
            if (mesh && !can_go(*mesh, to_unreal(from), to_unreal(to))) continue;
            visits_[node] = {cost, best.node};
            push(node, cost, distance_units(to, graph.nodes[goal_]));
        }
    }
    if (frontier_.empty()) status_ = SearchStatus::unreachable;
    return status_;
}

} // namespace amr::nav
