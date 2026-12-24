namespace swap_inputs {
using preview_audit::Case;
using preview_audit::Path;

std::vector<Case> batch(const std::string& group,int layoutOffset=0) {
    const bool validation=group=="wait" || group=="screen" || group=="look" || group=="unseen26";
    const bool slack=group=="slack" || validation;
    const bool intervention=group=="order";
    const bool fresh=group=="trace" || slack || intervention;
    const bool replicate=group=="replica" || fresh;
    const bool dense=group=="dense" || replicate, hard=group!="normal";
    require(dense || group=="normal" || group=="stress","unknown swap group");
    const auto sizes=dense?std::vector<int>{15,16}:std::vector<int>{9,12,15,25};
    const int first=group=="unseen26"?34000:group=="look"?30000:group=="screen"?27000:intervention?24000:validation?21000:slack?18000:fresh?15000:replicate?12000:dense?8800:hard?7400:6500;
    const int layouts=slack?16:replicate?32:dense?16:8;
    const int draws=replicate && !fresh?8:4;
    std::vector<Case> cases;
    for (int n:sizes) for (int block=first+layoutOffset; block<first+layoutOffset+layouts; block+=8)
        for (auto in:priority_trials::unseen(n,block)) {
            if (in.variant!="draw0") continue;
            const int index=std::stoi(in.name.substr(in.name.find('_')+1));
            if (dense) detour_trials::compact(in,index);
            std::mt19937 rng(17000000+100*n+index);
            std::bernoulli_distribution good(in.review?0.9:0.7);
            for (int draw=0;draw<draws;++draw) {
                in.variant="draw"+std::to_string(draw);
                in.outcomes.clear();
                for (int j=0;j<n;++j) in.outcomes+=good(rng)?(in.review?'P':'O'):(in.review?'F':'W');
                if (!hard) {
                    for (int level=0;level<3;++level)
                        cases.push_back({yield_survey::paired(in,level),std::to_string(level)});
                    continue;
                }
                auto reverse=detour_trials::stress(in,false,index);
                auto random=detour_trials::stress(in,true,index);
                for (int salt=1;random.ports==reverse.ports;++salt) {
                    require(salt<=100,"duplicate stress wiring");
                    random=detour_trials::stress(in,true,index+salt*10000);
                }
                cases.push_back({reverse,"reverse"});
                cases.push_back({random,"random"});
            }
        }
    require(cases.size()==(slack?256:fresh?512:replicate?1024:hard?256:384),"incorrect number of swap cases");
    return cases;
}

void freezeGroup(const Path& root,const std::string& g) {
    std::filesystem::create_directories(root/g);
    std::ofstream out(root/g/"inputs.csv");
    out<<detour_trials::manifest(batch(g));
    require(out.good(),"swap input write");
}

void freeze(const Path& root) {
    for (const std::string g:{"normal","stress","dense"}) freezeGroup(root,g);
}
} // namespace swap_inputs
