#pragma once
#include "dmf/router.hpp"
#include <functional>

namespace cycle_probe {
using namespace dmf;
using Hook=std::function<void(const Router&,const std::vector<PibtAgent>&,PibtAssignment&)>;
struct Attempt {
    int tick,id;
    bool stalled,cycle,early,target;
};
struct Audit {
    int tick=0;
    std::vector<Attempt> attempts;
};
inline thread_local Audit* audit=nullptr;
inline thread_local Hook* current=nullptr;
struct Scope {
    Scope(Hook* hook,Audit* log) {
        if (current || audit) throw std::logic_error("nested recovery");
        current=hook;
        audit=log;
    }
    ~Scope() {current=nullptr; audit=nullptr;}
    Scope(const Scope&)=delete;
    Scope& operator=(const Scope&)=delete;
};
} // namespace cycle_probe
