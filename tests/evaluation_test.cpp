#include "../backend/evaluation.hpp"
#include <iostream>
void check(bool ok){if(!ok)throw std::runtime_error("evaluation mismatch");}
template<class F>void invalid(F f){
    try{f();}catch(const std::invalid_argument&){return;}
    throw std::runtime_error("expected invalid input");
}
int main(){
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
    std::cout<<"evaluation OK\n";
}