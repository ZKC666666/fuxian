namespace wave_trials {
using preview_audit::Case;
using preview_audit::Path;
using swap_trials::Trial;
using site_preview::series;

void checkInputs(const Path& dir, const std::vector<Case>& batch) {
    std::ifstream input(dir/"inputs.csv");
    std::ostringstream text;
    text << input.rdbuf();
    require(text.str()==detour_trials::manifest(batch), "wave manifest mismatch");
}

void writeProfile(std::ostream& out, const Case& c, const std::string& group, char method, bool first) {
    wave_profile::Record record;
    std::map<bool,Trial> runs;
    for (bool enabled : {first,!first}) {
        wave_profile::Request request(enabled ? &record : nullptr);
        runs.try_emplace(enabled,c,method);
    }
    const auto& measured=runs.at(true);
    const auto& control=runs.at(false);
    dependency_trials::match(measured.result.history,control.result.history);
    require(measured.modules==control.modules, "timing changed module choices");
    const auto& clock=measured.clock;
    long long rest=clock.cycles.at(2)-clock.placement.at(2);
    for (int k=1;k<wave_profile::count;++k) rest-=record.ns[k];
    require(rest>=0 && record.calls[wave_profile::dispatch]==1,"inconsistent timing spans");
    out << group << ',' << c.prefix(method) << c.input.count << ',' << c.input.side << ','
        << measured.result.log.finish << ',' << first << ',' << control.clock.cycles.at(2)
        << ',' << clock.cycles.at(2) << ',' << clock.placement.at(2) << ',' << clock.choiceNs
        << ',' << record.newFields << ',' << rest;
    for (int k=1;k<wave_profile::count;++k) out << ',' << record.ns[k] << ',' << record.calls[k];
    out << '\n';
}

void profile(const Path& root, const Path& archive) {
    std::ofstream out(root/"step3.csv");
    out << "group,layout,variant,level,method,n,side,finish,profile_first,control_ns,tick_ns,"
           "placement_ns,choice_ns,new_fields,other_ns";
    for (int k=1;k<wave_profile::count;++k)
        out << ',' << wave_profile::names[k] << "_ns," << wave_profile::names[k] << "_calls";
    out << '\n';
    for (const std::string group : {"normal","stress","dense","replica"}) {
        auto batch=swap_inputs::batch(group);
        const bool fresh=group=="replica";
        checkInputs((fresh ? root : archive)/group,batch);
        int idx=0, previous=0;
        for (const auto& c:batch) {
            if (c.input.variant!="draw0") continue;
            if (c.input.count!=previous) {
                previous=c.input.count;
                std::cout << group << " profile n=" << previous << std::endl;
                Trial(c,'A');
                if (fresh) Trial(c,'B');
            }
            const bool first=(idx%2)==0;
            if (fresh && (idx/2)%2) writeProfile(out,c,group,'B',!first);
            writeProfile(out,c,group,'A',first);
            if (fresh && !(idx/2%2)) writeProfile(out,c,group,'B',!first);
            ++idx;
        }
    }
    out.flush();
    require(out.good(),"cannot write step3.csv");
}

struct PairRun {
    std::map<char,Trial> runs;

    PairRun(const Case& c, bool bFirst) {
        for (char m:std::string(bFirst?"BA":"AB")) runs.try_emplace(m,c,m);
        const auto& a=at('A');
        const auto& b=at('B');
        checkPrefix(a.result.history,b.result.history,2);
        if (!b.decision.accept) dependency_trials::match(a.result.history,b.result.history);
    }
    const Trial& at(char m) const { return runs.at(m); }
};

void reportRun(std::ostream& out, const Case& c, const PairRun& pair, bool bFirst) {
    const auto& b=pair.at('B');
    for (char m:std::string("AB")) {
        const auto& t=pair.at(m);
        out << c.prefix(m) << c.input.count << ',' << t.result.log.finish << ',' << bFirst << ','
            << b.decision.pair.first << ',' << b.decision.pair.second << ',' << t.clock.choiceNs << ',';
        series(out,t.modules);
        out << ',';
        series(out,t.clock.cycles);
        out << '\n';
    }
}

void replicate(const Path& root, const std::vector<Case>& batch) {
    std::ofstream out(root/"runs.csv");
    out << "layout,variant,level,method,n,finish,b_first,i,j,choice_ns,modules,cycles_ns\n";
    int index=0,previous=0;
    for (const auto& c:batch) {
        if (previous!=c.input.count) {
            previous=c.input.count;
            std::cout << "replica n=" << previous << std::endl;
            for (char m:std::string("AB")) Trial(c,m);
        }
        // Balance the run order over both draws and physical layouts.
        const bool bFirst=(index+index/2+index/16)%2;
        const PairRun pair(c,bFirst);
        reportRun(out,c,pair,bFirst);
        ++index;
    }
    out.flush();
    require(out.good(),"cannot write runs.csv");
}

// The ordinary protocol labels the final route of group k as 3*n+1+k.
// Resolve its producer from the run log, even when another group finishes first.
int revealed(const Trial& t, int n, int k) {
    const auto& log=t.result.log;
    const auto producer=log.producers.find(3*n+1+k);
    if (producer==log.producers.end()) return 0;
    return log.operations.at(producer->second).finish;
}

void writeTerminals(std::ostream& out, const Case& c, int flip, const PairRun& pair) {
    const int n=c.input.count;
    const auto [i,j]=pair.at('B').decision.pair;
    for (char m:std::string("AB")) {
        const auto& t=pair.at(m);
        const auto& log=t.result.log;
        std::vector<int> detect,issued,arrival,idle;
        for (int k=0;k<n;++k) {
            detect.push_back(revealed(t,n,k));
            const auto route=log.routes.find(3*n+1+k);
            if (route==log.routes.end()) {
                require(log.finish<0,"missing terminal route");
                issued.push_back(0);
                arrival.push_back(0);
                idle.push_back(0);
                continue;
            }
            const auto& r=route->second;
            const Point target=c.input.outcomes[k]=='O' ? Point{29,0} : Point{0,29};
            require(r.target==target && r.issued>detect.back() && detect.back()>0,
                    "unexpected terminal target or detection time");
            issued.push_back(r.issued);
            arrival.push_back(r.arrival);
            idle.push_back(r.idle);
        }
        out << c.prefix(m) << flip << ',' << i << ',' << j << ',' << c.input.outcomes << ',' << log.finish;
        for (const auto* values:{&detect,&issued,&arrival,&idle}) {
            out << ',';
            series(out,*values);
        }
        out << '\n';
    }
}

void branches(const Path& root, const std::vector<Case>& batch) {
    std::ofstream out(root/"branches.csv");
    out << "layout,variant,level,method,flip,i,j,outcomes,finish,detect,issued,arrival,idle\n";
    int count=0;
    for (const auto& c:batch) {
        if (c.input.variant!="draw0") continue;
        const PairRun original(c,false);
        if (!original.at('B').decision.accept) continue;
        writeTerminals(out,c,-1,original);
        const int n=c.input.count;
        for (int k=0;k<n;++k) {
            auto changed=c;
            char& outcome=changed.input.outcomes[k];
            outcome=outcome=='O'?'W':'O';
            const PairRun flip(changed,k%2);
            for (char m:std::string("AB")) {
                const auto& before=original.at(m);
                const auto& after=flip.at(m);
                require(before.modules==after.modules,"branch leaked into placement");
                const int end=revealed(before,n,k);
                require(end==revealed(after,n,k),"branch leaked into detection");
                if (end) checkPrefix(before.result.history,after.result.history,end);
                else dependency_trials::match(before.result.history,after.result.history);
            }
            writeTerminals(out,changed,k,flip);
            ++count;
        }
    }
    std::cout << count << " single branch changes" << std::endl;
    out.flush();
    require(out.good(),"cannot write branches.csv");
}

void example(const Path& root, const std::string& layout, const std::string& level, int k) {
    const auto batch=swap_inputs::batch("replica");
    checkInputs(root/"replica",batch);
    const auto start=std::find_if(batch.begin(),batch.end(),[&](const Case& c) {
        return c.input.name==layout && c.level==level && c.input.variant=="draw0";
    });
    require(start!=batch.end() && k>=0 && k<start->input.count,"invalid example");
    delay_pilot::timelineEnabled=true;
    auto changed=*start;
    changed.input.variant="flip"+std::to_string(k);
    auto& outcome=changed.input.outcomes[k];
    outcome=outcome=='O'?'W':'O';
    const PairRun base(*start,false), flip(changed,true);
    std::ofstream paths(root/"example_paths.csv"), timeline(root/"example_routes.csv");
    paths << "layout,variant,level,method,tick,moves,positions,starts,completions\n";
    timeline << "layout,variant,level,method,drop,issued,first_move,arrival,moved,idle,x,y,"
                "module,placed,start,finish,held,output_wait\n";
    for (char m:std::string("AB")) {
        const int end=revealed(base.at(m),start->input.count,k);
        require(end>0,"missing detection");
        checkPrefix(base.at(m).result.history,flip.at(m).result.history,end);
        for (bool altered:{false,true}) {
            const auto& c=altered?changed:*start;
            const auto& result=(altered?flip:base).at(m).result;
            preview_audit::trace(c,m,result,paths);
            for (const auto& [id,r]:result.log.routes) {
                const auto& op=result.log.operations.at(r.operation);
                timeline << c.prefix(m) << id << ',' << r.issued << ',' << r.firstMove << ','
                         << r.arrival << ',' << r.moved << ',' << r.idle << ',' << r.target.x
                         << ',' << r.target.y << ',' << op.module << ',' << op.placed << ','
                         << op.start << ',' << op.finish << ',' << op.held << ',' << op.outputWait << '\n';
            }
        }
    }
    paths.flush();
    timeline.flush();
    require(paths.good() && timeline.good(),"cannot write example");
    delay_pilot::timelineEnabled=false;
}

void run(const Path& root, const Path& archive, const std::string& mode) {
    delay_pilot::timelineEnabled=true;
    if (mode=="profile") profile(root,archive);
    else {
        auto batch=swap_inputs::batch("replica");
        checkInputs(root/"replica",batch);
        if (mode=="replicate") replicate(root,batch);
        else if (mode=="branches") branches(root,batch);
        else throw std::invalid_argument("unknown wave study");
    }
    delay_pilot::timelineEnabled=false;
}
} // namespace wave_trials
