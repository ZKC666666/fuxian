#pragma once

#include "dmf/execution_loop.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>

namespace delay_pilot {
inline std::string xy(dmf::Point p) {
    return std::to_string(p.x) + "/" + std::to_string(p.y);
}

struct Case46 {
    std::ostream& trace;
    std::ostream& snapshot;
    std::string mode;
    dmf::RouteDecisionTrace decision;
    std::map<int, dmf::RoutingTask> tasks;

    void record(const dmf::StepReport& r, const dmf::DropletPositions& before,
                const dmf::DropletPositions& previous, const dmf::DropletPositions& after,
                const dmf::UpperLayer& upper, const dmf::Router& router) {
        for (const auto& task : r.routing_tasks) tasks.insert_or_assign(task.droplet, task);
        const int id = decision.droplet;
        if (before.count(id) && tasks.count(id)) {
            const auto& task = tasks.at(id);
            const auto p = before.at(id);
            const auto move = std::find_if(r.moves.begin(), r.moves.end(),
                [id](const auto& m){ return m.droplet == id; });
            const auto chosen = move == r.moves.end() ? p : move->to;
            const auto observed = std::find_if(r.observed.begin(), r.observed.end(),
                [id](const auto& m){ return m.droplet == id; });
            const auto actual = observed == r.observed.end() ? p : observed->observed;
            trace << mode << ',' << r.step << ',' << id << ',' << task.module_id << ','
                  << xy(task.target) << ',' << xy(p) << ',' << xy(chosen) << ',' << xy(actual)
                  << ',' << decision.action << ',' << router.pairSearches() << ',';
            for (const auto& c : decision.candidates) {
                trace << xy(c.point) << '=' ;
                if (!c.rejection.empty()) trace << c.rejection;
                else trace << c.cost << '/' << c.future_cost;
                trace << ' ';
            }
            trace << ',';
            if (r.step <= 24) {
                for (const auto& [other, q] : before) {
                    if (other == id || std::max(std::abs(q.x-p.x),std::abs(q.y-p.y))>4) continue;
                    auto old = previous.count(other) ? previous.at(other) : q;
                    trace << other << ':' << xy(old) << '>' << xy(q) << ' ';
                }
            }
            trace << '\n';
        }
        for (const auto& a : r.route_arrivals) tasks.erase(a.droplet);
        if (r.step != 128 || id != 3 || mode == "base") return;
        for (const auto& [drop, q] : after) {
            auto old = before.count(drop) ? before.at(drop) : q;
            snapshot << mode << ",drop," << drop << ',' << xy(q) << ',' << xy(old) << ",\n";
        }
        for (const auto& [drop, task] : tasks)
            snapshot << mode << ",task," << drop << ',' << xy(task.target) << ','
                     << task.module_id << ",\n";
        for (const auto& m : upper.activeBlockages())
            snapshot << mode << ",active," << m.id << ',' << xy(m.top_left) << ',' << m.side << ",\n";
        for (const auto& u : upper.upcomingBlockages()) {
            snapshot << mode << ",reserved," << u.module.id << ',' << xy(u.module.top_left)
                     << ',' << u.module.side << ',';
            for (int owner : u.inputs) snapshot << owner << ' ';
            snapshot << '\n';
        }
    }
};

struct WitnessReplay {
    std::map<int,dmf::DropletPositions> pulses;
    std::ostream& result;
    std::string mode;

    WitnessReplay(const std::filesystem::path& path, std::ostream& out, std::string label)
        : result(out), mode(std::move(label)) {
        std::ifstream in(path);
        std::string line;
        std::getline(in,line);
        while (std::getline(in,line)) {
            std::replace(line.begin(),line.end(),',',' ');
            std::istringstream row(line);
            std::string name;
            int step;
            dmf::Point a{}, b{};
            if (!(row >> name >> step >> a.x >> a.y >> b.x >> b.y))
                throw std::runtime_error("malformed witness");
            if (name == mode && !pulses.emplace(step,dmf::DropletPositions{{3,a},{4,b}}).second)
                throw std::runtime_error("duplicate witness pulse");
        }
        if (pulses.size()!=8 || pulses.begin()->first!=128 || pulses.rbegin()->first!=135)
            throw std::runtime_error("unexpected witness range");
    }

    void record(const dmf::StepReport& r, const dmf::DropletPositions& after,
                const dmf::DynamicDag& dag) {
        const auto frame = pulses.find(r.step);
        if (frame != pulses.end() && after != frame->second)
            throw std::runtime_error("whole-protocol replay diverged from witness");
        if (r.step < 128) return;
        for (const auto& arrival : r.route_arrivals)
            result << mode << ',' << r.step << ",arrival," << arrival.droplet << ','
                   << dag.operation(arrival.operation).spec_id << '\n';
        for (const auto& [label,events] : {std::pair{"start",&r.started},
                                          std::pair{"complete",&r.completed}})
            for (int op : *events) {
                const auto& instance = dag.operation(op);
                const auto name = instance.spec_id=="finish" ? dag.blockName(instance.block_instance)
                                                              : instance.spec_id;
                result << mode << ',' << r.step << ',' << label << ",," << name << '\n';
            }
    }
};
}
