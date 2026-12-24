// Read-only rollout from a single contested command. No protocol outcomes or logs.
namespace horizon_model {
using Score=std::pair<int,int>;
using Scores=std::array<Score,17>;
using Mask=unsigned long long;
constexpr int side=30;
constexpr int infinity=std::numeric_limits<int>::max();
constexpr std::array<int,5> depths={1,2,4,8,16};
int cell(Point p) { return side*p.y+p.x; }
bool inside(Point p) {return p.x>=0 && p.x<side && p.y>=0 && p.y<side;}

struct Body {
    int id,region,job;
    Point goal;
    const std::vector<int>* field;
};

struct Snapshot {
    const Router& router;
    std::vector<Body> bodies;
    std::vector<Point> past,start,first;
    std::array<int,16> tails{};
    size_t moving=0;

    Snapshot(const Router& r,const std::vector<PibtAgent>& agents,
             const std::vector<Point>& commands,int jobs):router(r),first(commands) {
        const auto& all=StallObserver::positions(r);
        require(jobs<=16 && all.size()<64 && StallObserver::obstacles(r).size()==900,"unsupported snapshot");
        const auto append=[&](int id,Point p,Point goal,const std::vector<int>* field) {
            const int job=field && id<=2*jobs?(id-1)/2:-1;
            bodies.push_back({id,field?StallObserver::allowedRegion(r,id):0,job,goal,field});
            start.push_back(p);
            const auto& previous=StallObserver::previous(r);
            const auto it=previous.find(id);
            past.push_back(it==previous.end()?p:it->second);
            if(job>=0) {
                const Point center{goal.x+(id%2?1:-1),goal.y};
                const int tail=preview_score::expectedTail(center,side,false,true);
                require(!tails[job] || tails[job]==tail,"pair has inconsistent targets");
                tails[job]=tail;
            }
        };
        for (const auto& a:agents)
            append(a.droplet,a.current,StallObserver::liveTasks(r).at(a.droplet).target,
                   &StallObserver::distances(r,a.droplet));
        moving=agents.size();
        for (const auto& [id,p]:all) {
            if (std::any_of(agents.begin(),agents.end(),[&](const auto& a){return a.droplet==id;})) continue;
            Point q=p;
            for (const auto& m:StallObserver::planned(r)) if(m.droplet==id) q=m.to;
            append(id,p,q,nullptr);
            first.push_back(q);
        }
        require(bodies.size()==all.size(),"snapshot dropped a body");
    }

    size_t indexOf(int id) const {
        for(size_t i=0;i<moving;++i) if(bodies[i].id==id) return i;
        throw std::logic_error("missing exchange participant");
    }
};

// Independent, quadratic safety check used only for the offline census.
void audit(const Snapshot& s,const std::vector<Point>& past,const std::vector<Point>& now,
           const std::vector<Point>& next) {
    const DropletGeometry g(1,2);
    for (size_t i=0;i<now.size();++i) {
        const auto p=next[i];
        require(inside(p) && priority_check::distance(now[i],p)<=1,"invalid projected displacement");
        if(i<s.moving)
            require(!StallObserver::restrictedBy(s.router,s.bodies[i].id,p),"projected obstacle");
        for(size_t j=0;j<now.size();++j) if(i!=j)
            require(g.separated(p,past[j]) && g.separated(p,now[j]) && g.separated(p,next[j]),
                    "projected spacing violation");
    }
}

struct Rollout {
    const Snapshot& s;
    std::vector<Point> previous,position;
    std::vector<PibtAgent> agents;
    std::array<int,64> arrived{};

    explicit Rollout(const Snapshot& scene):s(scene),previous(s.start),position(s.first) {
        agents.reserve(s.moving);
        for(size_t i=0;i<s.moving;++i) {
            agents.push_back({s.bodies[i].id,{},{}});
            agents.back().candidates.reserve(5);
        }
    }

    void advance(bool check) {
        std::array<Mask,side*side> excluded{};
        for(size_t i=0;i<position.size();++i) {
            for(Point p:{previous[i],position[i]})
                for(int y=std::max(0,p.y-1);y<=std::min(side-1,p.y+1);++y)
                    for(int x=std::max(0,p.x-1);x<=std::min(side-1,p.x+1);++x)
                        excluded[y*side+x]|=Mask{1}<<i;
        }
        const auto& blocked=StallObserver::obstacles(s.router);
        const auto& regions=StallObserver::regions(s.router);
        for(size_t i=0;i<s.moving;++i) {
            const auto& body=s.bodies[i];
            auto& a=agents[i];
            const auto p=position[i];
            a.current=p;
            auto& choices=a.candidates;
            choices.clear();
            const auto& cost=*body.field;
            if(!arrived[i]) {
                for(Point d:std::array<Point,4>{{{1,0},{0,1},{-1,0},{0,-1}}}) {
                    const Point q{p.x+d.x,p.y+d.y};
                    if(!inside(q)) continue;
                    const int k=cell(q);
                    if(blocked[k] || cost[k]==infinity || (excluded[k]&~(Mask{1}<<i))) continue;
                    if(body.region!=-1 && regions[k] && regions[k]!=body.region) continue;
                    choices.push_back({q,0});
                }
            }
            choices.push_back({p,0});
            // Stable insertion order for ties (right, down, left, up, wait).
            for(size_t k=1;k<choices.size();++k)
                for(size_t j=k;j && cost[cell(choices[j].destination)]<cost[cell(choices[j-1].destination)];--j)
                    std::swap(choices[j],choices[j-1]);
        }
        auto plan=assignPibtStep(agents,DropletGeometry(1,2));
        require(plan.complete,"incomplete preview");
        auto& next=plan.destinations;
        next.insert(next.end(),position.begin()+s.moving,position.end());
        if(check) audit(s,previous,position,next);
        previous.swap(position);
        position.swap(next);
    }

    Score score(int h) const {
        std::array<int,16> ready{};
        for(size_t i=0;i<s.moving;++i) {
            const auto& body=s.bodies[i];
            if(body.job<0) continue;
            const int remaining=body.field->at(cell(position[i]));
            const int estimate=arrived[i]?arrived[i]:h+(remaining==infinity?901:remaining);
            ready[body.job]=std::max(ready[body.job],estimate);
        }
        Score value{};
        for(size_t j=0;j<ready.size();++j) if(ready[j]) {
            const int t=ready[j]*10+s.tails[j];
            value.first=std::max(value.first,t);
            value.second+=t;
        }
        return value;
    }

    Scores run(int depth,bool check) {
        Scores result{};
        if(check) audit(s,s.past,s.start,position);
        for(int h=1;h<=depth;++h) {
            if(h>1) advance(check);
            for(size_t i=0;i<s.moving;++i)
                if(!arrived[i] && position[i]==s.bodies[i].goal) arrived[i]=h;
            if(h==depth || (check && (h&(h-1))==0)) result[h]=score(h);
        }
        return result;
    }
};
} // namespace horizon_model
