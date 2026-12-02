#pragma once

#include "dmf/routing_task.hpp"

#include <array>
#include <iosfwd>
#include <string>
#include <vector>

namespace dmf::benchmark {

struct Rectangle {
    Point top_left;
    int width;
    int height;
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
};

class RouteGrid {
public:
    explicit RouteGrid(const RoutingWorkload& workload);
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

std::array<Point, 4> neighbors(Point point);
int manhattanDistance(Point a, Point b);
bool separated(Point a, Point b, int minimum_separation);
std::vector<RoutingWorkload> loadRoutingWorkloads(std::istream& input);

}  // namespace dmf::benchmark
