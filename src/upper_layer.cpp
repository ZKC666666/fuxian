#include "dmf/upper_layer.hpp"

#include <algorithm>
#include <stdexcept>
#include <utility>

namespace dmf {

UpperLayer::UpperLayer(DynamicDag& dag, VirtualChip chip,
                       std::map<OperationType, ModuleProfile> profiles,
                       DropletPositions& positions,
                       std::map<OperationType, Point> terminal_ports,
                       std::map<std::string, Point> dispense_ports,
                       int minimum_separation, int droplet_side)
    : dag_(dag), chip_(std::move(chip)), profiles_(std::move(profiles)),
      terminal_ports_(std::move(terminal_ports)),
      dispense_ports_(std::move(dispense_ports)),
      geometry_(droplet_side, minimum_separation), positions_(positions) {
    if (droplet_side > chip_.moduleSide()) {
        throw std::invalid_argument("droplet footprint exceeds module size");
    }
    const long long pair_width = static_cast<long long>(droplet_side) +
                                 std::max(2, geometry_.anchorSeparation());
    for (const auto& [type, profile] : profiles_) {
        const bool module_profile =
            (type == OperationType::Mix || type == OperationType::Detect ||
             type == OperationType::Split) &&
            profile.width >= droplet_side && profile.height >= droplet_side &&
            profile.width <= chip_.moduleSide() &&
            profile.height <= chip_.moduleSide() &&
            (type != OperationType::Mix || profile.width >= pair_width) &&
            (type != OperationType::Split ||
             (droplet_side == 1 && minimum_separation <= 2 &&
              profile.width == 3 && profile.height == 1));
        const bool dispense_profile = type == OperationType::Dispense &&
                                      profile.width == droplet_side &&
                                      profile.height == droplet_side;
        if (profile.duration_cycles <= 0 ||
            (!module_profile && !dispense_profile)) {
            throw std::invalid_argument("unsupported module profile");
        }
    }
    for (const auto& [droplet, position] : positions_) {
        if (droplet <= 0 || !chip_.contains(position, droplet_side)) {
            throw std::invalid_argument("invalid initial droplet position");
        }
    }
    const auto edge_port = [&](Point port) {
        return chip_.contains(port, droplet_side) &&
               (port.x == 0 || port.x == chip_.width() - droplet_side ||
                port.y == 0 || port.y == chip_.height() - droplet_side);
    };
    for (const auto& [type, port] : terminal_ports_) {
        if ((type != OperationType::Output && type != OperationType::Waste) ||
            !edge_port(port)) {
            throw std::invalid_argument("invalid terminal port");
        }
    }
    if (terminal_ports_.count(OperationType::Output) != 0 &&
        terminal_ports_.count(OperationType::Waste) != 0 &&
        terminal_ports_.at(OperationType::Output) == terminal_ports_.at(OperationType::Waste)) {
        throw std::invalid_argument("output and waste ports must differ");
    }
    for (const auto& [name, port] : dispense_ports_) {
        if (name.empty() || !edge_port(port)) {
            throw std::invalid_argument("invalid dispense port");
        }
    }
}

std::vector<Point> UpperLayer::targetsFor(OperationType type,
                                          const VirtualModule& module,
                                          std::size_t input_count) const {
    const int span = module.side - dropletSide();
    const auto center = module.center(dropletSide());
    if ((type == OperationType::Mix || type == OperationType::Detect) && input_count == 2) {
        const int spacing = std::max(2, geometry_.anchorSeparation());
        if (spacing > span) throw std::invalid_argument("module cannot fit both inputs safely");
        const int left = module.top_left.x + (span - spacing) / 2;
        return {{left, center.y}, {left + spacing, center.y}};
    }
    if ((type == OperationType::Detect || type == OperationType::Split) &&
        input_count == 1) return {center};
    throw std::invalid_argument("operation has unsupported input count");
}

std::vector<RoutingTask> UpperLayer::placeReadyOperations() {
    std::vector<RoutingTask> tasks;
    for (const auto operation : dag_.readyOperations()) {
        const auto type = dag_.operationType(operation);
        const auto inputs = dag_.inputsIfReady(operation);
        if (!inputs) continue;  // An earlier placement may have reserved a shared droplet.

        if (type == OperationType::Dispense) {
            const auto& name = dag_.operation(operation).spec_id;
            const auto port = dispense_ports_.find(name);
            if (port == dispense_ports_.end() ||
                profiles_.count(OperationType::Dispense) == 0) {
                throw std::logic_error("dispense operation has no port or profile");
            }
            if (!inputs->empty()) throw std::invalid_argument("dispense has input droplets");
            if (!portAvailable(port->second)) continue;
            dag_.reserveOperation(operation);
            placements_.emplace(operation,
                                Placement{std::nullopt, {}, {}, {}, false,
                                          port->second});
            continue;
        }

        if (type == OperationType::Output || type == OperationType::Waste) {
            const auto port = terminal_ports_.find(type);
            if (port == terminal_ports_.end()) {
                throw std::logic_error("terminal operation has no configured port");
            }
            if (inputs->size() != 1) {
                throw std::invalid_argument("terminal operation requires one input droplet");
            }
            dag_.reserveOperation(operation);
            Placement placement{std::nullopt, *inputs, {}, {}, false};
            placement.targets.emplace(inputs->front(), port->second);
            placements_.emplace(operation, std::move(placement));
            tasks.push_back({operation, inputs->front(), port->second, 0});
            continue;
        }

        const auto profile = profiles_.find(type);
        if (profile == profiles_.end()) continue;

        std::vector<Point> positions;
        for (const auto droplet : *inputs) positions.push_back(positions_.at(droplet));
        std::vector<Point> occupied;
        if (type == OperationType::Detect && inputs->size() == 2) {
            for (const auto& [droplet, point] : positions_) {
                if (std::find(inputs->begin(), inputs->end(), droplet) == inputs->end()) {
                    occupied.push_back(point);
                }
            }
        }
        const auto module = chip_.nearestFree(positions, profile->second, occupied, dropletSide());
        if (!module) continue;
        const auto targets = targetsFor(profile->first, *module, inputs->size());

        dag_.reserveOperation(operation);
        chip_.reserve(module->id, operation);
        Placement placement{*module, *inputs, {}, {}, false};
        for (std::size_t index = 0; index < inputs->size(); ++index) {
            placement.targets.emplace(inputs->at(index), targets.at(index));
            tasks.push_back({operation, inputs->at(index), targets.at(index), module->id});
        }
        placements_.emplace(operation, std::move(placement));
    }
    return tasks;
}

bool UpperLayer::reportArrival(OperationInstanceId operation, DropletId droplet,
                               const std::set<int>& held_modules) {
    auto& placement = placements_.at(operation);
    if (placement.running) throw std::logic_error("operation is already running");
    const auto target = placement.targets.find(droplet);
    if (target == placement.targets.end()) {
        throw std::invalid_argument("droplet is not routed to this operation");
    }
    if (!(positions_.at(droplet) == target->second)) {
        throw std::logic_error("droplet has not reached its routing target");
    }
    placement.arrived.insert(droplet);
    return tryStart(placement, operation, held_modules);
}

bool UpperLayer::tryStart(Placement& placement, OperationInstanceId operation,
                          const std::set<int>& held_modules) {
    if (placement.running || placement.arrived.size() != placement.inputs.size()) return false;
    if (placement.dispense_port &&
        !outputSpaceFree(placement, {*placement.dispense_port})) return false;
    if (placement.module) {
        const auto& module = *placement.module;
        if (held_modules.count(module.id) != 0) return false;
        for (const auto& [droplet, position] : positions_) {
            if (placement.targets.count(droplet) != 0) continue;
            if (squaresOverlap(position, dropletSide(), module.top_left, module.side)) {
                return false;
            }
        }
    }
    dag_.startOperation(operation);
    placement.running = true;
    return true;
}

bool UpperLayer::portAvailable(Point port) const {
    for (const auto& [droplet, position] : positions_) {
        (void)droplet;
        if (!geometry_.separated(port, position)) return false;
    }
    for (const auto& [operation, placement] : placements_) {
        (void)operation;
        if (!placement.dispense_port) continue;
        const auto other = *placement.dispense_port;
        if (!geometry_.separated(port, other)) return false;
    }
    return true;
}

std::vector<Point> UpperLayer::outputPositions(
    OperationInstanceId operation, const Placement& placement) const {
    switch (dag_.operationType(operation)) {
        case OperationType::Dispense: return {*placement.dispense_port};
        case OperationType::Mix: return {placement.module->center(dropletSide())};
        case OperationType::Detect:
            return targetsFor(OperationType::Detect, *placement.module, placement.inputs.size());
        case OperationType::Split: {
            const auto center = placement.module->center();
            return {{center.x - 1, center.y}, {center.x + 1, center.y}};
        }
        case OperationType::Output:
        case OperationType::Waste: return {};
    }
    throw std::logic_error("unknown operation type");
}

bool UpperLayer::outputSpaceFree(const Placement& placement,
                                  const std::vector<Point>& outputs) const {
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        if (!chip_.contains(outputs[index], dropletSide())) return false;
        for (std::size_t other = 0; other < index; ++other) {
            if (!geometry_.separated(outputs[index], outputs[other])) return false;
        }
        for (const auto& [droplet, position] : positions_) {
            if (std::find(placement.inputs.begin(), placement.inputs.end(), droplet) !=
                placement.inputs.end()) continue;
            if (!geometry_.separated(outputs[index], position)) return false;
        }
    }
    return true;
}

bool UpperLayer::canFinishOperation(
    OperationInstanceId operation, const std::vector<DropletId>& outputs) const {
    const auto& placement = placements_.at(operation);
    if (!placement.running) throw std::logic_error("operation has not started");
    const auto locations = outputPositions(operation, placement);
    if (outputs.size() != locations.size()) {
        throw std::invalid_argument("wrong number of physical operation outputs");
    }
    for (const auto droplet : outputs) {
        if (positions_.count(droplet) != 0) {
            throw std::invalid_argument("operation output id already occupies the chip");
        }
    }
    return outputSpaceFree(placement, locations);
}

std::vector<OperationInstanceId> UpperLayer::tryStartPlacedOperations(
    const std::set<int>& held_modules) {
    std::vector<OperationInstanceId> started;
    for (auto& [operation, placement] : placements_) {
        if (tryStart(placement, operation, held_modules)) started.push_back(operation);
    }
    return started;
}

void UpperLayer::finishOperation(OperationInstanceId operation,
                                  std::vector<DropletId> outputs,
                                  std::optional<std::string> outcome) {
    auto& placement = placements_.at(operation);
    if (!canFinishOperation(operation, outputs)) {
        throw std::logic_error("operation output positions are occupied");
    }
    const auto locations = outputPositions(operation, placement);
    dag_.finishOperation(operation, outputs, std::move(outcome));
    for (const auto droplet : placement.inputs) positions_.erase(droplet);
    for (std::size_t index = 0; index < outputs.size(); ++index) {
        positions_[outputs[index]] = locations[index];
    }
    if (placement.module) {
        chip_.release(placement.module->id, operation);
    }
    placements_.erase(operation);
}

bool UpperLayer::hasPlacement(OperationInstanceId operation) const {
    return placements_.count(operation) != 0;
}

int UpperLayer::durationFor(OperationInstanceId operation) const {
    const auto type = dag_.operationType(operation);
    if (type == OperationType::Output || type == OperationType::Waste) return 1;
    return profiles_.at(type).duration_cycles;
}

const VirtualModule& UpperLayer::moduleFor(OperationInstanceId operation) const {
    const auto& module = placements_.at(operation).module;
    if (!module) throw std::logic_error("terminal operation has no module");
    return *module;
}

std::optional<Point> UpperLayer::dispensePortOf(OperationInstanceId operation) const {
    return placements_.at(operation).dispense_port;
}

std::vector<VirtualModule> UpperLayer::activeBlockages() const {
    std::vector<VirtualModule> blockages;
    for (const auto& [operation, placement] : placements_) {
        (void)operation;
        if (placement.running && placement.module) blockages.push_back(*placement.module);
        if (placement.running && placement.dispense_port) {
            blockages.push_back({-operation, *placement.dispense_port, dropletSide()});
        }
    }
    return blockages;
}

std::vector<UpcomingBlockage> UpperLayer::upcomingBlockages() const {
    std::vector<UpcomingBlockage> upcoming;
    for (const auto& [operation, placement] : placements_) {
        (void)operation;
        if (!placement.running && placement.module) {
            upcoming.push_back({*placement.module, placement.inputs});
        }
    }
    return upcoming;
}

Point UpperLayer::positionOf(DropletId droplet) const {
    return positions_.at(droplet);
}

}  // namespace dmf
