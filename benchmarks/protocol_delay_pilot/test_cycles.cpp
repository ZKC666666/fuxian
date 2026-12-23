#include "cycle_recovery.hpp"
#include <stdexcept>

using namespace cycle_recovery;

void check(bool condition) {
    if (!condition) throw std::runtime_error("local cycle invariant failed");
}

int main() {
    History h;
    for (int t=1;t<=24;++t) h.record(t,1,{t%12,0});
    check(h.repeats(12) && !h.repeats(6));
    h.record(26,1,{2,0});
    check(h.size==1);
    h.record(27,2,{3,0});
    check(h.size==1);

    std::map<int,RoutingTask> tasks{{3,{7,3,{27,40},59}},{4,{7,4,{29,40},59}}};
    std::vector<PibtAgent> agents{{3,{28,40},{}},{4,{26,41},{}}};
    Detector detector;
    for (int t=1;t<=24;++t) check(detector.detect(t,agents,tasks).ids.empty());
    detector.reset();
    for (int t=1;t<=8;++t) {
        agents[1].current.y=(t%4==0)?40:41;
        const auto group=detector.detect(t,agents,tasks);
        if (t<8) check(group.ids.empty());
        else check(group.period==4 && group.ids==std::vector<int>({3,4}));
    }
    detector.reset();
    tasks[4].target=tasks[3].target;
    for (int t=1;t<=16;++t) {
        agents[1].current.y=40+t%2;
        check(detector.detect(t,agents,tasks).ids.empty());
    }
}
