auto* experiment = delay_pilot::probe;
    if (experiment && (!blockage_signature_.empty() || !crossing_modules_.empty() ||
        !delay_pilot::ownReservation(upcoming_blockages_, positions_, tasks_, pair_plan_)))
        throw std::logic_error("unexpected pair outside the reserved-module experiment");
    if (experiment && !experiment->active) ++experiment->stats.attempts;
    if (experiment && experiment->method != delay_pilot::Method::Bfs) {
        auto& active = experiment->active;
        auto& stats = experiment->stats;
        if (!active) {
            active.emplace(droplets, start, goals, width_, height_, search_limit, stats);
        } else if (!active->matches(droplets, start, goals)) {
            throw std::logic_error("frozen pair changed during search");
        }
        const bool sliced = experiment->method == delay_pilot::Method::Sliced;
        const auto result = active->advance(candidates, safeMove, sliced, pair_plan_, stats);
        if (result == delay_pilot::Result::Waiting) {
            for (int i = 0; i < 2; ++i) {
                if (!legal(start[i], droplets[i], occupied))
                    throw std::logic_error("unsafe hold during search");
                occupied.planned[index(start[i])] = droplets[i];
                pending_.push_back({droplets[i], start[i], start[i]});
            }
            return true;
        }
        active.reset();
        if (result == delay_pilot::Result::Found) {
            pair_history_.clear();
            return replayPairStep(occupied, trace);
        }
        ++pair_recovery_failures_;
        if (stats.truncated) ++delay_pilot::limitHits;
        return false;
    }
