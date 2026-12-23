#include "cycle_recovery.hpp"
#include "progress_detector.hpp"
#include <stdexcept>

using namespace cycle_recovery;

void check(bool condition) {
    if (!condition) throw std::runtime_error("local cycle invariant failed");
}

void testPeriods() {
    PeriodDetector<24> medium;
    PeriodDetector<48> wide;
    Detector basic;
    std::map<int,RoutingTask> tasks{{1,{1,1,{1,4},0}},{2,{2,2,{0,5},0}}};
    std::vector<PibtAgent> agents{{1,{0,0},{}},{2,{0,2},{}}};
    for (int period:{24,48}) {
        medium.reset();
        wide.reset();
        basic.reset();
        for (int t=1;t<=period*2;++t) {
            agents[0].current.x=(t-1)%period==0?1:0;
            check(basic.detect(t,agents,tasks).ids.empty());
            check(medium.detect(t,agents,tasks).period==(period==24 && t==48?24:0));
            check(wide.detect(t,agents,tasks).period==(t==period*2?period:0));
        }
    }
}

void testProgress() {
    ProgressDetector d;
    std::map<int,RoutingTask> tasks{{1,{1,1,{0,4},0}},{2,{2,2,{0,5},0}}};
    std::vector<PibtAgent> agents{{1,{0,0},{}},{2,{0,2},{}}};
    for (int t=1;t<=13;++t) {
        agents[0].current.x=(t-1)%2;
        check(d.detect(t,agents,tasks).ids.empty()==(t<13));
    }
    agents[0].current={0,1};
    agents[1].current={0,3};
    check(d.detect(14,agents,tasks).ids.empty());
    for (int t=15;t<=37;++t) check(d.detect(t,agents,tasks).ids.empty());
    tasks[1].operation=8;
    agents[0].current.x=1;
    check(d.detect(38,agents,tasks).ids.empty());
    check(d.detect(40,agents,tasks).ids.empty());
    tasks[1].target=tasks[2].target;
    for (int t=41;t<=60;++t) {
        agents[0].current.x=t%2;
        check(d.detect(t,agents,tasks).ids.empty());
    }
}

int main() {
    testPeriods();
    testProgress();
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
