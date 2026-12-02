#pragma once

#include "dmf/routing_task.hpp"

#include <array>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace dmf::benchmark {

struct Rectangle {
    Point top_left;
    int width;
    int height;

    int area() const { return width * height; }
    bool contains(Point point) const;
    bool operator==(const Rectangle& other) const;
};

struct BlockageLimits {
    int min_count;
    int max_count;
    int min_percent;
    int max_percent;

    bool permits(int count, long long covered, int cells) const;
};

struct BlockageChange {
    int step;
    bool add;
    Rectangle rectangle;
};

struct RouteRequest {
    int release_step;
    Point source;
    Point target;
    DropletId droplet = 0;
};

struct RoutingWorkload {
    std::string name;
    int seed;
    int width;
    int height;
    int steps;
    int capacity;
    int separation;
    std::vector<Rectangle> obstacles;
    std::vector<RouteRequest> requests;
    std::optional<BlockageLimits> blockage_limits = std::nullopt;
    std::vector<BlockageChange> changes = {};
};

class RouteGrid {
public:
    explicit RouteGrid(const RoutingWorkload& workload);
    RouteGrid(int width, int height, const std::vector<Rectangle>& obstacles);
    int index(Point point) const { return point.y * width_ + point.x; }
    Point point(int index) const { return {index % width_, index / width_}; }
    int cellCount() const { return static_cast<int>(blocked_.size()); }
    bool open(Point point) const;
    std::vector<VirtualModule> blockageCells() const;

private:
    int width_;
    int height_;
    std::vector<unsigned char> blocked_;
};

class DynamicBlockages {
public:
    explicit DynamicBlockages(const RoutingWorkload& workload);
    const BlockageChange* changeAt(int step);
    const char* apply(const BlockageChange& change, RouteGrid& grid,
                      const DropletPositions& positions, const DropletPositions& targets);
    int count() const { return static_cast<int>(obstacles_.size()); }
    int covered() const { return covered_; }

private:
    const RoutingWorkload& workload_;
    std::vector<Rectangle> obstacles_;
    std::size_t next_ = 0;
    int covered_ = 0;
};

std::array<Point, 4> neighbors(Point point);
int manhattanDistance(Point a, Point b);
bool separated(Point a, Point b, int minimum_separation);
std::vector<RoutingWorkload> loadRoutingWorkloads(std::istream& input);

}  // namespace dmf::benchmark
