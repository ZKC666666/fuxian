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

namespace {

bool fits(const Rectangle& rectangle, int width, int height) {
    const auto p = rectangle.top_left;
    return p.x >= 0 && p.y >= 0 && rectangle.width >= 1 && rectangle.height >= 1 &&
           p.x <= width - rectangle.width && p.y <= height - rectangle.height;
}

}  // namespace

bool Rectangle::contains(Point p) const {
    return p.x >= top_left.x && p.x < top_left.x + width &&
           p.y >= top_left.y && p.y < top_left.y + height;
}

bool Rectangle::operator==(const Rectangle& other) const {
    return top_left == other.top_left && width == other.width && height == other.height;
}

bool BlockageLimits::permits(int count, long long covered, int cells) const {
    return min_count <= count && count <= max_count &&
           100LL * covered >= 1LL * min_percent * cells &&
           100LL * covered <= 1LL * max_percent * cells;
}

RouteGrid::RouteGrid(const RoutingWorkload& workload)
    : RouteGrid(workload.width, workload.height, workload.obstacles) {}

RouteGrid::RouteGrid(int width, int height, const std::vector<Rectangle>& obstacles)
    : width_(width), height_(height) {
    if (width_ < 1 || height_ < 1 || height_ > std::numeric_limits<int>::max() / width_) {
        throw std::invalid_argument("invalid workload dimensions");
    }
    blocked_.resize(static_cast<std::size_t>(width_) * height_);
    for (const auto& obstacle : obstacles) {
        const auto p = obstacle.top_left;
        if (!fits(obstacle, width_, height_)) {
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

DynamicBlockages::DynamicBlockages(const RoutingWorkload& workload)
    : workload_(workload), obstacles_(workload.obstacles) {
    for (const auto& rectangle : obstacles_) covered_ += rectangle.area();
}

const BlockageChange* DynamicBlockages::changeAt(int step) {
    if (next_ == workload_.changes.size() || workload_.changes[next_].step != step) return nullptr;
    return &workload_.changes[next_++];
}

const char* DynamicBlockages::apply(const BlockageChange& change, RouteGrid& grid,
                                   const DropletPositions& positions, const DropletPositions& targets) {
    const auto& rectangle = change.rectangle;
    const auto existing = std::find(obstacles_.begin(), obstacles_.end(), rectangle);
    if (change.add == (existing != obstacles_.end())) return "already_in_state";
    const int direction = change.add ? 1 : -1;
    const auto next_covered = covered_ + 1LL * direction * rectangle.area();
    if (!workload_.blockage_limits->permits(count() + direction, next_covered, grid.cellCount())) {
        return "outside_limits";
    }
    if (change.add) {
        const auto covers = [&](const auto& item) { return rectangle.contains(item.second); };
        if (std::any_of(positions.begin(), positions.end(), covers)) return "occupied";
        if (std::any_of(targets.begin(), targets.end(), covers)) return "active_target";
        for (int y = rectangle.top_left.y; y < rectangle.top_left.y + rectangle.height; ++y) {
            for (int x = rectangle.top_left.x; x < rectangle.top_left.x + rectangle.width; ++x) {
                if (!grid.open({x, y})) return "overlap";
            }
        }
        obstacles_.push_back(rectangle);
    } else {
        obstacles_.erase(existing);
    }
    grid = RouteGrid(workload_.width, workload_.height, obstacles_);
    covered_ = static_cast<int>(next_covered);
    return "applied";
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
        } else if (kind == "limits" && workload && !workload->blockage_limits) {
            BlockageLimits limits{};
            if (!(row >> limits.min_count >> limits.max_count >> limits.min_percent >> limits.max_percent) ||
                limits.min_count < 0 || limits.min_count > limits.max_count || limits.min_percent < 0 ||
                limits.min_percent > limits.max_percent || limits.max_percent > 100) {
                fail("expected limits MIN_COUNT MAX_COUNT MIN_PERCENT MAX_PERCENT");
            }
            workload->blockage_limits = limits;
        } else if ((kind == "add" || kind == "remove") && workload && workload->blockage_limits) {
            BlockageChange change{};
            auto& rectangle = change.rectangle;
            change.add = kind == "add";
            if (!(row >> change.step >> rectangle.top_left.x >> rectangle.top_left.y >>
                  rectangle.width >> rectangle.height) ||
                change.step < 1 || change.step > workload->steps ||
                (!workload->changes.empty() && change.step <= workload->changes.back().step)) {
                fail("expected add or remove STEP X Y WIDTH HEIGHT in strictly increasing steps");
            }
            workload->changes.push_back(change);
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
            if (workload->blockage_limits) {
                const DynamicBlockages obstacles(*workload);
                if (!workload->blockage_limits->permits(obstacles.count(), obstacles.covered(), grid.cellCount())) {
                    fail("initial blockage count or covered area is outside limits");
                }
                for (const auto& change : workload->changes) {
                    if (!fits(change.rectangle, workload->width, workload->height)) {
                        fail("blockage change is outside the grid");
                    }
                }
            }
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
