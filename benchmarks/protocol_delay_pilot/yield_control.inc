namespace yield_control {
using decision_trials::close;

struct Yield {
    int a,b,operationA,operationB,start;
    Point origin,wanted,first,exit;
    bool maintaining,following;
    bool involves(int id) const { return id==a || id==b; }
};

struct Stats {
    int starts=0,swaps=0,planned=0,changed=0,completed=0,aborted=0;
};

// The ranking hook sees actual positions. The assignment hook may only
// choose destinations from the current legal candidate lists.
class Controller {
    const bool usePath;
    std::vector<Yield> active;
    const Router* router=nullptr;
    int step=0;

    bool refresh(Yield& y,std::vector<int>& order) {
        const auto& tasks=StallObserver::liveTasks(*router);
        const auto& actual=StallObserver::positions(*router);
        const auto a=std::find(order.begin(),order.end(),y.a);
        const auto b=std::find(order.begin(),order.end(),y.b);
        if (a==order.end() || b==order.end() || step-y.start>3 ||
            tasks.at(y.a).operation!=y.operationA || tasks.at(y.b).operation!=y.operationB ||
            !(actual.at(y.a)==y.origin)) return false;
        const auto now=actual.at(y.b);
        if (!(now==y.first)) y.maintaining=false;
        if (y.following && !(now==(step==y.start+1 ? y.first : y.exit))) y.following=false;
        if (y.maintaining && a>b) {
            std::iter_swap(a,b);
            ++stats.swaps;
        }
        return y.maintaining || y.following;
    }

    void orderBefore(int t,std::vector<int>& order,const Router& r) {
        router=&r;
        const bool missed=t!=step+1;
        step=t;
        active.erase(std::remove_if(active.begin(),active.end(),[&](Yield& y) {
            bool tracing=y.following;
            bool keep=!missed && refresh(y,order);
            if (tracing && (!keep || !y.following)) ++stats.aborted;
            return !keep;
        }),active.end());
    }

    static size_t findAgent(const std::vector<PibtAgent>& agents,int id) {
        auto it=std::find_if(agents.begin(),agents.end(),[&](const auto& x){return x.droplet==id;});
        if (it==agents.end()) throw std::logic_error("missing yield participant");
        return it-agents.begin();
    }

    // Validate both moves together before changing either one. Third parties
    // retain their assignments, including any earlier independent pair.
    bool follow(const Yield& y,const std::vector<PibtAgent>& agents,
                const DropletGeometry& geometry,std::vector<Point>& next) {
        const size_t a=findAgent(agents,y.a), b=findAgent(agents,y.b);
        const Point pa=step==y.start+3 ? y.wanted : y.origin;
        const Point pb=y.exit;
        const auto allowed=[&](size_t i,Point p) {
            const auto& list=agents[i].candidates;
            return std::any_of(list.begin(),list.end(),[&](auto c){return c.destination==p;});
        };
        if (!allowed(a,pa) || !allowed(b,pb) || !geometry.separated(pa,pb)) return false;
        for (size_t k=0;k<next.size();++k) {
            if (k==a || k==b) continue;
            if (!geometry.separated(pa,next[k]) || !geometry.separated(pb,next[k])) return false;
        }
        if (!(next[a]==pa && next[b]==pb)) ++stats.changed;
        next[a]=pa;
        next[b]=pb;
        return true;
    }

    void begin(const PriorityTransfer& e,const std::vector<PibtAgent>& agents,
               const std::vector<Point>& next) {
        if (e.depth!=1 || !close(e.proposed,e.wanted)) return;
        const int a=e.requester,b=e.receiver;
        for (const auto& y:active) if (y.involves(a) || y.involves(b)) return;
        const size_t i=findAgent(agents,a),j=findAgent(agents,b);
        const Point origin=agents[i].current,from=agents[j].current,first=e.proposed;
        if (!(next[i]==origin && next[j]==first) || first==from) return;
        const Point exit{2*first.x-from.x,2*first.y-from.y};
        const auto& tasks=StallObserver::liveTasks(*router);
        const bool plan=usePath && !close(exit,e.wanted) && !close(exit,origin) &&
                        StallObserver::candidateCost(*router,b,exit)>=0 &&
                        StallObserver::candidateCost(*router,a,e.wanted)>=0;
        active.push_back({a,b,tasks.at(a).operation,tasks.at(b).operation,step,
                          origin,e.wanted,first,exit,true,plan});
        ++stats.starts;
        stats.planned+=plan;
    }

public:
    Stats stats;
    explicit Controller(bool path):usePath(path) {}
    void attach(task_priority::Trial& ranking,conflict::Trial& timer,int trigger=0) {
        ranking.adjust=[this](int t,auto& order,const Router& r){orderBefore(t,order,r);};
        timer.afterAssignment=[this,trigger](const auto& agents,const auto& geometry,PibtAssignment& assigned){
            if (!router) throw std::logic_error("missing order hook");
            if (step<trigger) return;
            for (auto& y:active) {
                if (!y.following) continue;
                if (!follow(y,agents,geometry,assigned.destinations)) {
                    y.following=false;
                    ++stats.aborted;
                } else if (step==y.start+3) {
                    y.following=false;
                    ++stats.completed;
                }
            }
            for (const auto& e:router->transfersLastStep()) begin(e,agents,assigned.destinations);
        };
    }
};
} // namespace yield_control
