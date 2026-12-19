#include "../backend/validation.hpp"
#include "../backend/season.hpp"
#include "../backend/evaluation.hpp"
#include <iostream>
void check(bool ok){if(!ok)throw std::runtime_error("evaluation mismatch");}
template<class F>void invalid(F f){
    try{f();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("expected invalid input");
}
int main(int, char** argv){
    app::initialize(argv[0]);
    remote::Json samples=remote::Json::array();
    for(int i=0;i<3;++i)samples.push_back({{"label","A"},{"group",std::to_string(i)}});
    invalid([&]{remote::GroupValidation::run(samples);});
    auto score=remote::GroupValidation::run(remote::FarmStudy::training());
    check(score.at("folds").size()==4);
    int total=0;
    for(auto& fold:score.at("folds")){
        check(fold.at("count")>0);
        total+=fold.at("count").get<int>();
    }
    check(score.at("count")==total&&score.at("metrics").at("count")==total);
    cv::Mat a=(cv::Mat_<uchar>(2,2)<<255,0,255,0);
    cv::Mat b=(cv::Mat_<uchar>(2,2)<<255,255,0,0);
    auto v=audit::zone(a.size(),{});
    auto m=audit::evaluate(a,b,v);
    check(m.tp==1&&m.tn==1&&m.fp==1&&m.fn==1&&m.kappa==0&&m.f1==0.5&&m.iou==1./3);
    check(audit::evaluate(a,a,v).kappa==1);
    cv::Mat empty=cv::Mat::zeros(a.size(),CV_8U);
    check(std::isnan(audit::evaluate(empty,empty,v).iou));
    invalid([&]{audit::evaluate(a,b,empty);});
    invalid([&]{audit::evaluate(a,b.row(0),v);});
    invalid([&]{audit::evaluate(a,b/2,v);});
    check(cv::countNonZero(audit::zone({6,6},{{1,1},{3,1},{3,3},{1,3}}))==9);
    invalid([]{audit::zone({5,5},{{0,0},{5,0},{2,2}});});
    invalid([]{audit::zone({5,5},{{0,0},{3,3},{0,3},{3,0}});});
    invalid([]{audit::zone({5,5},{{1,1},{2,2}});});
    using remote::Json;
    Json data={{"labels","plot,crop,yield_kg_ha\nA,wheat,3000\nB,,\n"}};
    for(auto day:{"2024-04-01","2024-02-29","2024-03-01"})
        data["observations"].push_back({{"name",day},{"values",{{"A",0.5},{"B",0.2}}}});
    auto season=remote::Season::assemble(data);
    check(season["dates"][0]=="2024-02-29"&&season["plots"][1]["test"]==true);
    data["observations"][0]["name"]="2023-02-29";
    invalid([&]{remote::Season::assemble(data);});
    data["observations"][0]["name"]="2024-02-29";
    invalid([&]{remote::Season::assemble(data);});
    data["observations"][0]["name"]="2024-04-01";
    data["labels"]="plot,crop,yield_kg_ha\nA,wheat,3000\nA,,\n";
    invalid([&]{remote::Season::assemble(data);});
    std::cout<<"evaluation OK\n";
}