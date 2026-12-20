#include "../../backend/algorithms/validation.hpp"
#include "../../backend/algorithms/season.hpp"
#include "../../backend/engine/evaluation.hpp"
#include <iostream>
#include "../../backend/core/performance.hpp"
#include "../../backend/engine/classification_metrics.hpp"
#include <thread>
#include "../../backend/engine/image_quality.hpp"
void check(bool ok){if(!ok)throw std::runtime_error("evaluation mismatch");}
template<class F>void invalid(F f){
    try{f();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("expected invalid input");
}
int main(int, char** argv){
    app::initialize(argv[0]);
    cv::Mat preview(4,4,CV_8UC3,cv::Scalar::all(255));
    preview.rowRange(0,2).setTo(0);
    cv::Mat valid(4,4,CV_8U,cv::Scalar(255));
    auto report=remote::ImageQuality::measure(preview,valid);
    check(report.at("mean")==127.5&&report.at("entropy")==1);
    valid.rowRange(0,2).setTo(0);
    report=remote::ImageQuality::measure(preview,valid);
    check(report.at("bright")==1&&report.at("validFraction")==.5);
    valid.setTo(0);
    invalid([&]{remote::ImageQuality::measure(preview,valid);});
    invalid([&]{survey::distance({1},{1,2});});
    std::vector<survey::Plot> plots;
    for(int i=0;i<10;++i){
        double x=i*.1;
        plots.push_back({std::to_string(i),i<5?"A":"B",100.+i,false,{x,x+.1}});
    }
    plots.push_back({"outside","X",1e8,true,{.1,.2}});
    survey::CropModel crop(plots);
    check(crop.classify({.1,.2},9,true)=="A");
    check(survey::RandomForest(plots).classify({.1,.2})=="A");
    survey::RidgeYield ridge(plots);
    check(std::isnan(ridge.predict({.1,.2},"X")));
    check(std::abs(ridge.predict({.2,.3},"A")-102)<1e-7);
    invalid([&]{crop.classify({.1,.2},-1);});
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
    auto concave=audit::zone({7,5},{{0,0},{6,0},{6,1},{2,1},{2,4},{0,4}});
    check(concave.at<uchar>(3,1)==255&&concave.at<uchar>(3,5)==0);
    invalid([]{audit::zone({8,8},{{0,0},{7,6},{0,5},{5,0}});});
    auto cells=audit::grid(concave,cv::Mat(5,7,CV_8U,cv::Scalar(255)));
    int all=0,fg=0;
    for(auto cell:cells){all+=cell.valid;fg+=cell.foreground;}
    check(all==35&&fg==cv::countNonZero(concave));
    check(m.mcc()==0&&m.specificity()==.5&&m.balanced()==.5);
    check(std::isnan(audit::evaluate(empty,empty,v).mcc()));
    auto multi=audit::classification({{3,1,0},{1,1,0},{0,0,0}});
    check(multi["count"]==6&&multi["rows"][2]["recall"].is_null());
    check(multi["rows"][0]["confused"]==1&&multi["macroF1"]==.625);
    invalid([]{audit::classification({{1,2},{-1,1}});});
    invalid([]{audit::classification({{0,0},{0,0}});});
    analysis::Performance perf;
    for(int i=1;i<=110;++i)perf.record("A",i,i%2==0);
    auto timing=perf.snapshot().at(0);
    check(timing["count"]==110&&timing["failed"]==55&&timing["p95Ms"]==105);
    auto submit=[&]{for(int i=0;i<100;++i)perf.record("B",10,true);};
    std::thread worker(submit);
    submit();
    worker.join();
    check(perf.snapshot().at(1).at("count")==200);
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