#pragma once
#include "farm_study.hpp"
#include <map>
#include <set>
namespace remote {
class GroupValidation {
public:
    static Json run(Json plots){
        std::map<std::string,std::set<std::string>> classes;
        for(auto& p:plots)classes[p.at("label").get<std::string>()].insert(p.at("group"));
        std::map<std::string,int> folds;
        for(auto& [crop,groups]:classes){
            if(groups.size()<4)throw std::invalid_argument("每类至少需要四个品种");
            int i=0;
            for(auto& group:groups)folds.emplace(group,i++%4);
        }
        Json rows=Json::array(),pairs=Json::array();
        std::map<std::string,std::map<std::string,int>> matrix;
        int correct=0;
        for(int fold=0;fold<4;++fold){
            for(auto& p:plots)p["test"]=folds.at(p.at("group"))==fold;
            auto result=FarmStudy::predict(plots,true);
            int hits=0;
            for(auto& r:result.at("rows")){
                ++matrix[r.at("actual")][r.at("label")];
                if(r.at("actual")==r.at("label"))++hits;
                pairs.push_back({r.at("observed"),r.at("yield")});
            }
            correct+=hits;
            rows.push_back({{"fold",fold+1},{"count",result.at("rows").size()},
                {"accuracy",result.at("accuracy")},{"metrics",result.at("metrics")}});
        }
        if(pairs.size()!=plots.size())throw std::logic_error("测试集覆盖不完整");
        return {{"folds",rows},{"matrix",matrix},{"count",plots.size()},
            {"accuracy",double(correct)/plots.size()},{"metrics",MathematicalAnalysis::errors(pairs)}};
    }
};
}
