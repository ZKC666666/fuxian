#pragma once
#include "dmf/pibt.hpp"
#include "site_probe.hpp"
#include <array>

namespace preview_score {
using namespace dmf;
using site_probe::Decision;
constexpr int horizon=3;

inline int distance(Point a,Point b) {
    return std::abs(a.x-b.x)+std::abs(a.y-b.y);
}

inline int occupancy(const Decision& d,Point center,const DropletPositions& all) {
    int count=0;
    for (int i=0;i<2;++i) {
        const Point a=d.sources[i],b{center.x+2*i-1,center.y};
        for (auto [id,p]:all) {
            if (id==d.drops[0] || id==d.drops[1]) continue;
            if (p.x>=std::min(a.x,b.x)-1 && p.x<=std::max(a.x,b.x)+1 &&
                p.y>=std::min(a.y,b.y)-1 && p.y<=std::max(a.y,b.y)+1) ++count;
        }
    }
    return count;
}

// Distances in tenths of a step. No future outcome or DAG is supplied.
inline int expectedTail(Point p,int side,bool review,bool first) {
    const Point waste{0,side-1};
    if (!review) return 7*distance(p,{side-1,0})+3*distance(p,waste);
    if (!first) return 0;
    return std::max(distance({p.x-1,p.y},waste),distance({p.x+1,p.y},waste));
}

struct Body {
    int id;
    Point old,now,goal;
};

struct Scene {
    int side;
    std::vector<Body> bodies;
    std::vector<VirtualModule> obstacles;

    bool safe(Point p,int id) const {
        if (p.x<0 || p.y<0 || p.x>=side || p.y>=side) return false;
        for (const auto& m:obstacles)
            if (squaresOverlap(p,1,m.top_left,m.side)) return false;
        for (const auto& b:bodies) {
            if (b.id==id) continue;
            for (Point q:{b.old,b.now})
                if (std::abs(p.x-q.x)<2 && std::abs(p.y-q.y)<2) return false;
        }
        return true;
    }

    // All occupied cells are excluded by the current/previous clearance test.
    // Only same-tick reservations remain for the original PIBT kernel.
    void advance() {
        std::vector<PibtAgent> agents;
        agents.reserve(bodies.size());
        for (const auto& b:bodies) {
            if (b.now==b.goal) continue;
            agents.push_back({b.id,b.now,{}});
            auto& options=agents.back().candidates;
            options.reserve(5);
            for (Point delta:{Point{1,0},{0,1},{-1,0},{0,-1},{0,0}}) {
                const Point p{b.now.x+delta.x,b.now.y+delta.y};
                if (safe(p,b.id)) options.push_back({p,0});
            }
            std::sort(options.begin(),options.end(),[&](auto a,auto c){
                auto key=[&](Point p){return std::make_tuple(distance(p,b.goal),p.x,p.y);};
                return key(a.destination)<key(c.destination);
            });
        }
        const auto step=assignPibtStep(agents,DropletGeometry(1,2));
        if (!step.complete) throw std::logic_error("preview lost safe wait");
        size_t i=0;
        for (auto& b:bodies) {
            b.old=b.now;
            if (!(b.now==b.goal)) b.now=step.destinations.at(i++);
        }
    }

    Scene aimed(Point center) const {
        Scene s=*this;
        // Both newly dispatched inputs are appended last in target order.
        s.bodies.at(bodies.size()-2).goal={center.x-1,center.y};
        s.bodies.back().goal={center.x+1,center.y};
        return s;
    }

    int lostProgress(Point center,int steps=horizon) const {
        auto s=aimed(center);
        int loss=0;
        for (const auto& b:s.bodies) loss-=std::max(0,distance(b.now,b.goal)-steps);
        for (int t=0;t<steps;++t) s.advance();
        for (const auto& b:s.bodies) loss+=distance(b.now,b.goal);
        return loss;
    }
};

inline Scene snapshot(int side,const Decision& d,const DropletPositions& all,
                      const std::vector<RoutingTask>& issued,const std::vector<VirtualModule>& blocks,
                      const site_probe::Timing& state) {
    Scene scene{side,{},blocks};
    scene.bodies.reserve(all.size());
    auto append=[&](int id,Point goal) {
        const auto prev=state.previous->find(id);
        const auto p=all.at(id);
        scene.bodies.push_back({id,prev==state.previous->end()?p:prev->second,p,goal});
    };
    for (const auto& [id,p]:all) {
        if (id==d.drops[0] || id==d.drops[1]) continue;
        const auto task=state.live->find(id);
        const auto next=std::find_if(issued.begin(),issued.end(),[&](auto t){return t.droplet==id;});
        append(id,next!=issued.end()?next->target:task!=state.live->end()?task->second.target:p);
    }
    for (int id:d.drops) append(id,all.at(id));
    return scene;
}

struct Selector {
    char method;
    int side;
    bool review;
    int decisions=0,changed=0,previews=0,positive=0;

    VirtualModule operator()(const Decision& d,const DropletPositions& all,
                             const std::vector<RoutingTask>& issued,
                             const std::vector<VirtualModule>& blocks) {
        auto best=d.shortlist.front();
        if (review && d.name.find("check_")!=0) return best;
        ++decisions;
        const auto& state=*site_probe::timer;
        const bool preview=method=='E' || method=='F';
        const bool predict=method=='C' || method=='F';
        std::optional<Scene> scene;
        if (preview) scene=snapshot(side,d,all,issued,blocks,state);
        std::optional<std::tuple<int,int,int,int>> bestKey;
        for (const auto& m:d.shortlist) {
            const auto [slow,offset,id]=d.score(m);
            const auto p=m.center();
            int score=10*slow;
            if (method=='D') score+=10*occupancy(d,p,all);
            if (predict) score+=expectedTail(p,side,review,state.tick==3);
            if (preview) {
                const int loss=scene->lostProgress(p);
                score+=10*loss;
                ++previews;
                positive+=loss>0;
            }
            const auto key=std::make_tuple(score,slow,offset,id);
            if (!bestKey || key<*bestKey) {
                bestKey=key;
                best=m;
            }
        }
        changed+=best.id!=d.original;
        return best;
    }
};
} // namespace preview_score
