#include "router_workload.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <istream>
#include <limits>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace dmf::benchmark {

RouteGrid::RouteGrid(const RoutingWorkload& workload)
    : width_(workload.width), height_(workload.height) {
    if (width_ < 1 || height_ < 1 || height_ > std::numeric_limits<int>::max() / width_) {
        throw std::invalid_argument("invalid workload dimensions");
    }
    blocked_.resize(static_cast<std::size_t>(width_) * height_);
    for (const auto& obstacle : workload.obstacles) {
        const auto p = obstacle.top_left;
        if (p.x < 0 || p.y < 0 || obstacle.width < 1 || obstacle.height < 1 ||
            p.x > width_ - obstacle.width || p.y > height_ - obstacle.height) {
            throw std::invalid_argument("workload obstacle is outside the grid");
        }
        for (int y = p.y; y < p.y + obstacle.height; ++y) {
            for (int x = p.x; x < p.x + obstacle.width; ++x) {
                auto& cell = blocked_[index({x, y})];
                if (cell) throw std::invalid_argument("workload obstacles overlap");
                cell = 1;
            }
        }
    }
}

bool RouteGrid::open(Point p) const {
    return p.x >= 0 && p.x < width_ && p.y >= 0 && p.y < height_ && !blocked_[index(p)];
}

std::vector<VirtualModule> RouteGrid::blockageCells() const {
    std::vector<VirtualModule> cells;
    for (int cell = 0; cell < cellCount(); ++cell) {
        if (blocked_[cell]) cells.push_back({cell + 1, point(cell), 1});
    }
    return cells;
}

std::array<Point, 4> neighbors(Point p) {
    return {{{p.x + 1, p.y}, {p.x, p.y + 1}, {p.x - 1, p.y}, {p.x, p.y - 1}}};
}

int manhattanDistance(Point a, Point b) {
    return std::abs(a.x - b.x) + std::abs(a.y - b.y);
}

bool separated(Point a, Point b, int minimum_separation) {
    return std::max(std::abs(a.x - b.x), std::abs(a.y - b.y)) >= minimum_separation;
}

std::vector<RoutingWorkload> loadRoutingWorkloads(std::istream& input) {
    std::vector<RoutingWorkload> workloads;
    std::optional<RoutingWorkload> workload;
    std::set<std::pair<std::string, int>> names;
    std::set<DropletId> droplets;
    std::string line;
    int line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        if (const auto comment = line.find('#'); comment != std::string::npos) line.erase(comment);
        std::istringstream row(line);
        std::string kind;
        if (!(row >> kind)) continue;
        const auto fail = [&](const char* reason) {
            throw std::invalid_argument("workload line " + std::to_string(line_number) + ": " + reason);
        };
        if (kind == "case" && !workload) {
            RoutingWorkload header{};
            if (!(row >> header.name >> header.seed >> header.width >> header.height >>
                  header.steps >> header.capacity >> header.separation) ||
                header.steps < 1 || header.capacity < 1 || header.separation < 1 ||
                !std::all_of(header.name.begin(), header.name.end(), [](unsigned char ch) {
                    return std::isalnum(ch) || ch == '_' || ch == '-';
                })) {
                fail("expected case NAME SEED WIDTH HEIGHT STEPS CAPACITY SEPARATION");
            }
            if (!names.emplace(header.name, header.seed).second) fail("duplicate case and seed");
            droplets.clear();
            workload = std::move(header);
        } else if (kind == "block" && workload) {
            Rectangle obstacle{};
            if (!(row >> obstacle.top_left.x >> obstacle.top_left.y >> obstacle.width >> obstacle.height)) {
                fail("expected block X Y WIDTH HEIGHT");
            }
            workload->obstacles.push_back(obstacle);
        } else if (kind == "task" && workload) {
            RouteRequest task{};
            if (!(row >> task.release_step >> task.source.x >> task.source.y >> task.target.x >> task.target.y)) {
                fail("expected task STEP SOURCE_X SOURCE_Y TARGET_X TARGET_Y [DROPLET]");
            }
            row >> std::ws;
            if (row.eof()) task.droplet = static_cast<DropletId>(workload->requests.size() + 1);
            else if (!(row >> task.droplet)) fail("invalid droplet id");
            if (task.droplet <= 0 || !droplets.insert(task.droplet).second) {
                fail("droplet id must be positive and unique in the case");
            }
            if (task.release_step < 1 || task.release_step > workload->steps ||
                (!workload->requests.empty() && task.release_step < workload->requests.back().release_step) ||
                task.source == task.target) {
                fail("tasks need ordered release steps inside the horizon and distinct endpoints");
            }
            workload->requests.push_back(task);
        } else if (kind == "end" && workload) {
            if (workload->requests.empty()) fail("case is missing tasks");
            const RouteGrid grid(*workload);
            for (const auto& task : workload->requests) {
                if (!grid.open(task.source) || !grid.open(task.target)) fail("task endpoint is blocked or outside");
            }
            workloads.push_back(std::move(*workload));
            workload.reset();
        } else {
            fail("unexpected record");
        }
        std::string extra;
        if (row >> extra) fail("unexpected field");
    }
    if (workload || workloads.empty()) throw std::invalid_argument("workload file is empty or missing end");
    return workloads;
}

}  // namespace dmf::benchmark
