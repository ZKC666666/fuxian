#include "dmf/placement.hpp"

#include <algorithm>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace dmf {

namespace {
int minimumSpan(int modules, int module_side) {
    if (modules <= 0 || module_side <= 0) {
        throw std::invalid_argument("invalid virtual chip dimensions");
    }
    const auto span = static_cast<long long>(module_side) * (2LL * modules + 1);
    if (span > std::numeric_limits<int>::max()) {
        throw std::invalid_argument("virtual chip dimensions are too large");
    }
    return static_cast<int>(span);
}
}  // namespace

bool operator==(Point left, Point right) {
    return left.x == right.x && left.y == right.y;
}

bool squareFits(Point top_left, int side, int width, int height) {
    return side > 0 && side <= width && side <= height && top_left.x >= 0 &&
           top_left.y >= 0 && top_left.x <= width - side && top_left.y <= height - side;
}

bool squaresOverlap(Point first, int first_side, Point second, int second_side) {
    const auto dx = static_cast<long long>(second.x) - first.x;
    const auto dy = static_cast<long long>(second.y) - first.y;
    const auto low = -static_cast<long long>(second_side);
    return dx > low && dx < first_side && dy > low && dy < first_side;
}

DropletGeometry::DropletGeometry(int side, int minimum_separation)
    : side_(side), minimum_separation_(minimum_separation) {
    if (side < 1 || minimum_separation < 1 ||
        minimum_separation > std::numeric_limits<int>::max() - (side - 1)) {
        throw std::invalid_argument("invalid droplet size or separation");
    }
}

bool DropletGeometry::separated(Point first, Point second) const {
    const auto dx = std::abs(static_cast<long long>(first.x) - second.x);
    const auto dy = std::abs(static_cast<long long>(first.y) - second.y);
    return std::max(dx, dy) >= anchorSeparation();
}

Point VirtualModule::center(int droplet_side) const {
    const int offset = (side - droplet_side) / 2;
    return {top_left.x + offset, top_left.y + offset};
}

VirtualChip::VirtualChip(int columns, int rows, int module_side)
    : VirtualChip(columns, rows, module_side,
                  minimumSpan(columns, module_side),
                  minimumSpan(rows, module_side)) {}

VirtualChip::VirtualChip(int columns, int rows, int module_side,
                         int electrode_width, int electrode_height)
    : columns_(columns), rows_(rows), module_side_(module_side),
      width_(electrode_width), height_(electrode_height) {
    if (module_side < 3 ||
        electrode_width < minimumSpan(columns, module_side) ||
        electrode_height < minimumSpan(rows, module_side)) {
        throw std::invalid_argument("invalid virtual chip dimensions");
    }
    int id = 1;
    for (int row = 0; row < rows; ++row) {
        for (int column = 0; column < columns; ++column) {
            const Point top_left{module_side * (2 * column + 1),
                                 module_side * (2 * row + 1)};
            modules_.push_back({id++, top_left, module_side});
        }
    }
}

bool VirtualChip::contains(Point point, int side) const {
    return squareFits(point, side, width_, height_);
}

std::optional<VirtualModule> VirtualChip::nearestFree(
    const std::vector<Point>& input_positions, ModuleProfile profile,
    const std::vector<Point>& occupied, int droplet_side) const {
    if (input_positions.empty() || profile.width <= 0 || profile.height <= 0 ||
        profile.width > module_side_ || profile.height > module_side_) {
        throw std::invalid_argument("invalid module placement request");
    }
    long long sum_x = 0;
    long long sum_y = 0;
    for (const auto point : input_positions) {
        if (!contains(point, droplet_side)) {
            throw std::invalid_argument("input footprint is outside chip");
        }
        sum_x += point.x;
        sum_y += point.y;
    }

    std::optional<VirtualModule> best;
    long long best_distance = std::numeric_limits<long long>::max();
    const auto count = static_cast<long long>(input_positions.size());
    for (const auto& module : modules_) {
        if (isReserved(module.id)) continue;
        bool has_unrelated_droplet = false;
        for (const auto p : occupied) {
            if (squaresOverlap(p, droplet_side, module.top_left, module.side)) {
                has_unrelated_droplet = true;
                break;
            }
        }
        if (has_unrelated_droplet) continue;
        const auto center = module.center(droplet_side);
        const long long dx = count * center.x - sum_x;
        const long long dy = count * center.y - sum_y;
        const long long distance = dx * dx + dy * dy;
        // Row-major module order resolves ties reproducibly.
        if (distance < best_distance) {
            best = module;
            best_distance = distance;
        }
    }
    return best;
}

void VirtualChip::reserve(int module_id, OperationInstanceId operation) {
    if (module_id <= 0 || module_id > static_cast<int>(modules_.size())) {
        throw std::out_of_range("unknown virtual module");
    }
    if (!reservations_.emplace(module_id, operation).second) {
        throw std::logic_error("virtual module is already reserved");
    }
}

void VirtualChip::release(int module_id, OperationInstanceId operation) {
    const auto found = reservations_.find(module_id);
    if (found == reservations_.end() || found->second != operation) {
        throw std::logic_error("virtual module reservation does not match operation");
    }
    reservations_.erase(found);
}

bool VirtualChip::isReserved(int module_id) const {
    return reservations_.count(module_id) != 0;
}

}  // namespace dmf
