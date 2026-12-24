namespace adaptive_trials {
using preview_audit::Case;
using preview_audit::Path;
using onset_trials::Attempt;

std::vector<Case> inputs(int first) {
    std::vector<Case> batch;
    for (auto c:swap_inputs::batch("unseen26",first-34000)) {
        auto& in=c.input;
        if (in.variant!="draw0") continue;
        int layout=std::stoi(in.name.substr(in.name.find('_')+1));
        require(in.side==30 && !in.review && in.handoff==0,"expected dense parallel protocol");
        std::mt19937 rng(929000000+in.count*100000+layout);
        for (int d=0;d<16;++d) {
            in.variant="draw"+std::to_string(d);
            for (auto& v:in.outcomes) v=rng()<3006477107u?'O':'W';
            batch.push_back(c);
        }
    }
    require(batch.size()==1024,"adaptive cases missing");
    return batch;
}

void run(const Path& root,const std::string& command) {
    if(command.find("freeze")==0) {
        const int first=std::stoi(command.substr(6));
        std::filesystem::create_directories(root);
        std::ofstream out(root/"inputs.csv");
        out<<detour_trials::manifest(inputs(first));
        require(out.good(),"manifest write failed");
        return;
    }
    throw std::invalid_argument("unknown adaptive command");
}
}
