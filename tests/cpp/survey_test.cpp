#include "../../backend/algorithms/survey_algorithms.hpp"
#include <iostream>
using namespace survey;
void check(bool valid,const char* message){
    if(!valid)throw std::runtime_error(message);
}
int main(){
    cv::Mat a=cv::Mat::zeros(9,9,CV_8U);
    a(cv::Rect(2,2,5,5)).setTo(255);
    auto truth=a.clone();
    a.at<uchar>(4,4)=0;
    a.at<uchar>(0,0)=255;
    auto before=compare(a,truth);
    check(before.fp==1&&before.fn==1&&before.tp==24,"confusion");
    auto s=clean(a,2,0,1);
    check(s.count==1&&s.pixels==25&&s.perimeter==20,"regions");
    check(compare(a,truth).measures()[4]==1,"IoU");
    cv::Mat roads=cv::Mat::zeros(9,9,CV_8U);
    roads(cv::Rect(1,2,7,5)).setTo(255);
    roads.col(4).setTo(0);
    check(clean(roads,1,1,0).count==1,"closing");
    std::vector<Plot> plots;
    for(double x:{.1,.2,.3,.4,.5}){
        plots.push_back({"","A",100+10*x,false,{x,x,x}});
        plots.push_back({"","B",300+10*x,false,{x+1,x+1,x+1}});
    }
    plots.push_back({"","B",32,true,{.2,.2,.2}});
    CropModel m(plots);
    check(DecisionTree(plots).classify({.2,.2,.2})=="A","tree");
    check(m.classify({.2,.2,.2},0)=="A"&&m.classify({.2,.2,.2},3)=="A","holdout");
    check(std::abs(m.predict({.2,.2,.2},"A",false)-102)<1e-6,"OLS");
    check(std::isnan(m.predict({.2,.2,.2},"A",true)),"rank");
    std::cout<<"PASS\n";
}
