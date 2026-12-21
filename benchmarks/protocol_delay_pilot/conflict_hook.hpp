#pragma once
#include "dmf/pibt.hpp"
#include <functional>
#include <stdexcept>

namespace conflict {
using Hook = std::function<void(const std::vector<dmf::PibtAgent>&,
                                const dmf::DropletGeometry&,dmf::PibtAssignment&)>;
inline thread_local Hook* current = nullptr;
using OrderHook=std::function<void(std::vector<int>&)>;
inline thread_local OrderHook* beforeAssignment=nullptr;
struct OrderScope {
    explicit OrderScope(OrderHook& hook) {
        if (beforeAssignment) throw std::logic_error("nested order experiment");
        if (hook) beforeAssignment=&hook;
    }
    ~OrderScope() { beforeAssignment=nullptr; }
    OrderScope(const OrderScope&)=delete;
    OrderScope& operator=(const OrderScope&)=delete;
};

struct Scope {
    explicit Scope(Hook& hook) {
        if (current) throw std::logic_error("nested conflict replay");
        if (hook) current = &hook;
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
    ~Scope() { current = nullptr; }
};
} // namespace conflict
