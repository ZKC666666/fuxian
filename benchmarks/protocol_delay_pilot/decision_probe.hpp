#pragma once
#include "dmf/router.hpp"
#include <array>

// These hooks are compiled only into the benchmark's private copy of dmf_core.
namespace decision_probe {
struct Search {
    int step, id;
    bool early;
    int length;
    dmf::Point first;
};

struct Replay {
    int step=0, omitAt=0, drop=0, hits=0;
    bool transfer=false;
    std::vector<Search>* searches=nullptr;
    std::vector<std::array<int,3>>* cleared=nullptr;
};
inline thread_local Replay* current=nullptr;

template<class States>
inline void recordClear(const States& states) {
    if (!current || !current->cleared) return;
    for (const auto& [id,state]:states) {
        if (state.stationary>0)
            current->cleared->push_back({current->step,id,state.stationary});
    }
}

struct Scope {
    Replay* previous=current;
    explicit Scope(Replay& replay) { current=&replay; }
    ~Scope() { current=previous; }
};

inline bool omit(int id,bool transfer) {
    if (!current || current->step!=current->omitAt || current->drop!=id ||
        current->transfer!=transfer) return false;
    ++current->hits;
    return true;
}

inline void afterSearch(int id,bool early,std::vector<dmf::Point>& remaining) {
    if (!current) return;
    if (current->searches) {
        const auto first=remaining.empty() ? dmf::Point{-1,-1} : remaining.back();
        current->searches->push_back({current->step,id,early,static_cast<int>(remaining.size()),first});
    }
    // Reject the newly computed path once. Subsequent routing calls are untouched.
    if (omit(id,false)) remaining.clear();
}
} // namespace decision_probe
