#include "dmf/router.hpp"

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace dmf {
namespace {
Point shift(Point p, Point d) { return {p.x+d.x,p.y+d.y}; }

bool prefer(PibtAgent& agent, Point goal) {
    auto& list=agent.candidates;
    auto it=std::find_if(list.begin(),list.end(),[&](auto c){ return c.destination==goal; });
    if (it==list.end()) return false;
    std::rotate(list.begin(),it,it+1);
    return true;
}
} // namespace

// The ordinary PIBT assignment is a same-state reference. The second pass changes
// ordering and preference only. It cannot insert a move rejected by the router.
class Router::ChainPlanner {
    Router& r;
    std::vector<PibtAgent>& agents;
    const PibtAssignment baseline;
    std::map<int,size_t> rank;
    std::vector<bool> taken;
    std::vector<size_t> order;

    const auto& field(int id) const {
        return r.fields_.at({r.index(r.tasks_.at(id).target),r.reservedFor(id)});
    }

    bool open(int id, Point p) const {
        return r.contains(p) && !r.blocked_[r.index(p)] && !r.upcomingBlocks(p,r.reservedFor(id))
            && field(id)[r.index(p)]!=std::numeric_limits<int>::max();
    }

    // A historical position cannot receive a priority. Multiple owners require
    // a different solver and are deliberately not reduced to the first owner.
    int blocker(int id, Point p) const {
        int owner=0;
        for (const auto& [other,q] : r.positions_) {
            if (other==id || r.geometry_.separated(p,q)) continue;
            if (owner) return -1;
            owner=other;
        }
        return owner;
    }

    bool eligible(size_t root, int parent, int id) const {
        auto it=rank.find(id);
        if (it==rank.end() || it->second<=root || taken[it->second]) return false;
        if (r.tasks_.at(parent).target==r.tasks_.at(id).target) return false;
        auto guard=r.clearances_.find(id);
        if (guard!=r.clearances_.end()) return guard->second.requester==parent;
        return baseline.destinations[it->second]==agents[it->second].current;
    }

    // Grant from root to leaf. A blocked intermediate agent waits for its
    // child. No speculative destination is ever placed in the command list.
    bool request(size_t root, size_t parent, Point wanted, int depth) {
        const auto& requester=agents[parent];
        const int id=blocker(requester.droplet,wanted);
        if (!eligible(root,requester.droplet,id)) return false;
        const size_t child=rank.at(id);
        auto& receiver=agents[child];
        const auto p=receiver.current;
        const Point side{wanted.y-requester.current.y,requester.current.x-wanted.x};
        for (Point delta : {side,Point{-side.x,-side.y}}) {
            const auto next=shift(p,delta);
            if (!open(id,next)) continue;
            if (!r.geometry_.separated(next,wanted)) {
                const auto exit=shift(next,delta);
                if (!open(id,exit) || !r.geometry_.separated(exit,wanted)) continue;
            }
            const int other=blocker(id,next);
            if (other==0) {
                if (!prefer(receiver,next)) continue; // includes history restrictions
            } else {
                if (depth>=2 || other<0 || !request(root,child,next,depth+1)) continue;
                if (!prefer(receiver,p)) throw std::logic_error("unsafe intermediate wait");
            }
            r.transfers_.push_back({agents[root].droplet,requester.droplet,id,wanted,
                                    next,baseline.destinations[child],depth});
            taken[child]=true;
            order.push_back(child);
            return true;
        }
        return false;
    }

    void tryRoot(size_t i) {
        auto& a=agents[i];
        const int id=a.droplet;
        if (!(baseline.destinations[i]==a.current) || r.clearances_.count(id)) return;
        const auto& cost=field(id);
        const int here=cost[r.index(a.current)];
        if (here==std::numeric_limits<int>::max()) return;
        for (auto q:r.neighbors(a.current)) {
            if (!open(id,q) || cost[r.index(q)]>=here) continue;
            if (request(i,i,q,1)) return;
        }
    }

    void protectClearances() {
        for (auto it=r.clearances_.begin();it!=r.clearances_.end();) {
            const int id=it->first;
            const auto& c=it->second;
            if (r.routing_step_>c.expires || !rank.count(c.requester) || !rank.count(id) ||
                r.tasks_.at(c.requester).operation!=c.requester_operation ||
                r.tasks_.at(id).operation!=c.receiver_operation ||
                !(c.from==r.positions_.at(c.requester)) || !(c.expected==r.positions_.at(id)) ||
                !open(c.requester,c.wanted)) {
                it=r.clearances_.erase(it);
                continue;
            }
            auto& agent=agents[rank.at(id)];
            if (!r.geometry_.separated(baseline.destinations[rank.at(id)],c.wanted))
                prefer(agent,agent.current);
            ++it;
        }
    }

public:
    ChainPlanner(Router& router, std::vector<PibtAgent>& list)
        : r(router), agents(list), baseline(assignPibtStep(list,router.geometry_)), taken(list.size()) {
        for (size_t i=0;i<agents.size();++i) rank.emplace(agents[i].droplet,i);
    }

    void run() {
        if (!baseline.complete) throw std::logic_error("incomplete reference assignment");
        protectClearances();
        for (size_t i=0;i<agents.size();++i) {
            if (taken[i]) continue;
            taken[i]=true;
            tryRoot(i);
            order.push_back(i);
        }
        if (r.transfers_.empty()) return;
        std::vector<PibtAgent> promoted;
        promoted.reserve(order.size());
        for (auto i:order) promoted.push_back(std::move(agents[i]));
        agents.swap(promoted);
    }
};

void Router::inheritPriority(std::vector<PibtAgent>& agents) {
    if (geometry_.anchorSeparation()!=2)
        throw std::logic_error("priority transfer requires anchor separation two");
    ChainPlanner(*this,agents).run();
}

void Router::rememberClearance(const PibtAssignment& assigned,const std::vector<PibtAgent>& agents) {
    for (const auto& t:transfers_) {
        const auto it=std::find_if(agents.begin(),agents.end(),[&](const auto& a){return a.droplet==t.receiver;});
        if (!(assigned.destinations.at(it-agents.begin())==t.proposed)) continue;
        // Revalidate against actual feedback on the next call, including failed moves.
        clearances_[t.receiver]={t.requester,positions_.at(t.requester),t.wanted,t.proposed,
            tasks_.at(t.requester).operation,tasks_.at(t.receiver).operation,routing_step_+2};
    }
}
} // namespace dmf
