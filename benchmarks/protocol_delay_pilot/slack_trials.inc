namespace slack_trials {
using preview_audit::Case;
using preview_audit::Path;
using swap_trials::Trial;
using task_priority::Mode;
using site_preview::series;
using wait_probe::Retention;

std::vector<int> margins(const impact::Timeline& log,int n) {
    require(log.finish>0,"missing baseline for offline analysis");
    std::vector<int> slack(4*n+1);
    for (int k=0;k<n;++k) {
        int a=2*k+1,b=a+1;
        const int latest=std::max(log.routes.at(a).arrival,log.routes.at(b).arrival);
        const int target=3*n+1+k;
        int left=log.finish-1-log.routes.at(target).arrival;
        require(left>=0,"negative slack");
        slack[a]=left+latest-log.routes.at(a).arrival;
        slack[b]=left+latest-log.routes.at(b).arrival;
        slack[2*n+1+k]=slack[target]=left;
    }
    return slack;
}

Mode rule(char m) {
    switch(m) {
        case 'R': case 'K': return Mode::Base;
        case 'D': return Mode::Distance;
        case 'W': return Mode::Wait;
        case 'P': return Mode::Prior;
        case 'O': return Mode::Slack;
        default: throw std::invalid_argument("unknown slack method");
    }
}

struct Sample {
    Retention memory;
    task_priority::Trial rank;
    Trial trial;

    Trial measure(const Case& c,char m,const std::vector<int>* offline) {
        wait_probe::Scope scope(m=='K'?&memory:nullptr);
        rank.baseSlack=offline;
        preview_audit::Options options;
        if (m!='R' && m!='K') options.ranking=&rank;
        return Trial(c,'B',{},{},nullptr,options);
    }

    Sample(const Case& c,char m,const std::vector<int>* offline)
        :rank{rule(m)},trial(measure(c,m,offline)) {}
};

void perturb(const Case& c,const Trial& base,const std::vector<int>& slack,std::ostream& out) {
    std::vector<int> ids;
    for (int i=1;i<=2*c.input.count;++i) ids.push_back(i);
    std::stable_sort(ids.begin(),ids.end(),[&](int a,int b){return slack[a]<slack[b];});
    const int n=static_cast<int>(ids.size());
    for (int idx:{0,n/2,n-1}) {
        const int d=ids[idx];
        const auto& original=base.result.log.routes.at(d);
        require(original.firstMove>0,"input never moved");
        preview_audit::Options options;
        options.pause={d,original.firstMove,5};
        const Trial test(c,'B',{},{},nullptr,options);
        checkPrefix(base.result.history,test.result.history,original.firstMove-1);
        require(test.modules==base.modules,"perturbation changed initial placement");
        const auto& log=test.result.log;
        require(log.withheld>0 && log.heldTicks==5,"incomplete intervention");
        const auto& r=log.routes.at(d);
        out << c.prefix('R') << (idx==0?"min":idx==n/2?"middle":"max") << ',' << d << ','
            << original.firstMove << ',' << log.withheld << ',' << slack[d] << ','
            << original.arrival << ',' << r.arrival << ',' << base.result.log.finish << ','
            << log.finish << '\n';
    }
}

void compare(const Path& root) {
    const auto batch=swap_inputs::batch("slack");
    wave_trials::checkInputs(root/"slack",batch);
    std::ofstream out(root/"runs.csv"),delay(root/"delays.csv"),baseline(root/"baseline.csv");
    std::ofstream stalls(root/"timeout_trace.csv");
    stalls << "layout,variant,level,method,tick,moves,positions,starts,completions\n";
    out << "layout,variant,level,method,n,finish,saves,changed,modules,first,cycles_ns\n";
    delay << "layout,variant,level,method,band,drop,first,withheld,slack,arrival,delayed,base,finish\n";
    baseline << "layout,variant,level,method,finish,arrival,slack\n";
    const std::string methods="RKDWPO";
    int index=0,previous=0;
    for (const auto& c:batch) {
        const Trial base(c,'B');
        const auto& log=base.result.log;
        const auto slack=margins(log,c.input.count);
        std::vector<int> arrival{0};
        for (int d=1;d<=4*c.input.count;++d) arrival.push_back(log.routes.at(d).arrival);
        baseline << c.prefix('R') << log.finish << ',';
        series(baseline,arrival);
        baseline << ',';
        series(baseline,slack);
        baseline << '\n';
        if (previous!=c.input.count) {
            previous=c.input.count;
            std::cout << "priority n=" << previous << std::endl;
            for (char m:methods) Sample(c,m,m=='O'?&slack:nullptr);
        }
        for (int j=0;j<int(methods.size());++j) {
            const char m=methods[(index+j)%methods.size()];
            const Sample sample(c,m,m=='O'?&slack:nullptr);
            const auto& t=sample.trial;
            require(base.modules==t.modules,"initial modules changed");
            if (m=='R') dependency_trials::match(base.result.history,t.result.history);
            if (t.result.log.finish<0) preview_audit::trace(c,m,t.result,stalls);
            out << c.prefix(m) << c.input.count << ',' << t.result.log.finish << ','
                << sample.memory.saves << ',' << sample.rank.changed << ',';
            series(out,t.modules);
            out << ',';
            series(out,sample.rank.first);
            out << ',';
            series(out,t.clock.cycles);
            out << '\n';
        }
        if (c.input.variant=="draw0") perturb(c,base,slack,delay);
        ++index;
    }
    out.flush(); delay.flush(); baseline.flush(); stalls.flush();
    require(out.good() && delay.good() && baseline.good() && stalls.good(),"cannot save priority comparison");
}

struct Focus {
    std::string layout,level;
    int flip,drop,from;
    std::vector<std::set<int>> times;
};

void focus(const Path& root,const Path& history) {
    const auto batch=swap_inputs::batch("replica");
    wave_trials::checkInputs(history/"replica",batch);
    std::ofstream out(root/"focus.csv");
    out << "layout,level,flip,drop,rule,kept_at,saves,bfs,arrival,finish,search_log\n";
    const std::vector<Focus> cases{
        {"new15_12002","random",0,5,49,{{49}}},
        {"new15_12002","random",14,5,48,{{48}}},
        {"new15_12006","reverse",13,15,80,{{80},{83},{80,83}}}
    };
    for (const auto& f:cases) {
        const auto it=std::find_if(batch.begin(),batch.end(),[&](const Case& c) {
            return c.input.name==f.layout && c.level==f.level && c.input.variant=="draw0";
        });
        require(it!=batch.end(),"case missing");
        Case c=*it;
        char& branch=c.input.outcomes[f.flip];
        branch=branch=='O'?'W':'O';
        const Trial base(c,'A');
        auto replay=[&](char m,const std::set<int>& times) {
            Retention memory;
            memory.onlyTicks=times;
            memory.onlyDrop=m=='S'?f.drop:0;
            wait_probe::Scope scope(m=='R'?nullptr:&memory);
            const branch_trace::Sample sample(c,'A','O');
            const auto& t=sample.trial;
            if (m=='R') dependency_trials::match(base.result.history,t.result.history);
            if (m=='S') {
                checkPrefix(base.result.history,t.result.history,*times.begin()-1);
                require(memory.saves>0,"selected counter not retained");
            }
            int first=0;
            std::ostringstream events;
            for (const auto& search:sample.searches) {
                if (search.id!=f.drop || search.step<f.from) continue;
                if (!first && search.length>0) first=search.step;
                events << search.step << '/' << search.length << ' ';
            }
            const auto& log=t.result.log;
            out << f.layout << ',' << f.level << ',' << f.flip << ',' << f.drop << ',' << m << ',';
            for (int step:times) out << (step==*times.begin()?"":" ") << step;
            const auto text=events.str();
            out << ',' << memory.saves << ',' << first << ',' << log.routes.at(f.drop).arrival
                << ',' << log.finish << ',' << text.substr(0,text.size()-1) << '\n';
        };
        replay('R',{});
        for (const auto& times:f.times) replay('S',times);
        replay('K',{});
    }
    out.flush();
    require(out.good(),"cannot save focus cases");
}

void run(const Path& root,const Path& history,const std::string& mode) {
    delay_pilot::timelineEnabled=true;
    if (mode=="focus") focus(root,history);
    else if (mode=="compare") compare(root);
    else throw std::invalid_argument("unknown slack mode");
    delay_pilot::timelineEnabled=false;
}
} // namespace slack_trials
