#pragma once

#include "dmf/dynamic_dag.hpp"

#include <map>
#include <optional>
#include <vector>

namespace dmf {

struct Point {
    int x;
    int y;
};

bool operator==(Point left, Point right);
using DropletPositions = std::map<DropletId, Point>;

bool squareFits(Point top_left, int side, int width, int height);
bool squaresOverlap(Point first, int first_side, Point second, int second_side);

// A protocol uses one droplet size. All positions are the square's top-left electrode.
class DropletGeometry {
public:
    explicit DropletGeometry(int side = 1, int minimum_separation = 2);

    int side() const { return side_; }
    int minimumSeparation() const { return minimum_separation_; }
    int anchorSeparation() const { return side_ - 1 + minimum_separation_; }
    bool separated(Point first, Point second) const;

private:
    int side_;
    int minimum_separation_;
};

struct ModuleProfile {
    int width;
    int height;
    int duration_cycles = 1;
};

struct VirtualModule {
    int id;
    Point top_left;
    int side;

    Point center(int droplet_side = 1) const;
};

// Virtual modules are separated by corridors one module wide.
class VirtualChip {
public:
    VirtualChip(int columns, int rows, int module_side = 3);
    VirtualChip(int columns, int rows, int module_side,
                int electrode_width, int electrode_height);

    bool contains(Point point, int side = 1) const;
    int width() const { return width_; }
    int height() const { return height_; }
    int moduleSide() const { return module_side_; }
    std::optional<VirtualModule> nearestFree(
        const std::vector<Point>& input_positions, ModuleProfile profile,
        const std::vector<Point>& occupied = {}, int droplet_side = 1) const;
    void reserve(int module_id, OperationInstanceId operation);
    void release(int module_id, OperationInstanceId operation);
    bool isReserved(int module_id) const;

private:
    int columns_;
    int rows_;
    int module_side_;
    int width_;
    int height_;
    std::vector<VirtualModule> modules_;
    std::map<int, OperationInstanceId> reservations_;
};

}  // namespace dmf
