#pragma once
#include "../algorithms/survey_algorithms.hpp"
namespace audit {
inline cv::Mat zone(cv::Size size,const std::vector<cv::Point>& points){
    cv::Mat mask(size,CV_8U,cv::Scalar(points.empty()?255:0));
    if(points.empty())return mask;
    if(points.size()<3||points.size()>128)throw std::invalid_argument("范围需要 3 至 128 个顶点");
    for(auto p:points)if(!cv::Rect({},size).contains(p))throw std::invalid_argument("顶点超出影像范围");
    if(!cv::isContourConvex(points))throw std::invalid_argument("请按顺序绘制无交叉的凸多边形");
    cv::fillConvexPoly(mask,points,255);
    return mask;
}
struct Metrics{
    int tp,fp,fn,tn;
    double iou,precision,recall,f1,accuracy,kappa;
};
inline Metrics evaluate(const cv::Mat& prediction,const cv::Mat& truth,const cv::Mat& valid){
    if(prediction.empty()||prediction.size()!=truth.size()||truth.size()!=valid.size()||
        truth.type()!=CV_8U||prediction.type()!=CV_8U||valid.type()!=CV_8U)
        throw std::invalid_argument("掩膜网格不匹配");
    if(cv::countNonZero((truth!=0)&(truth!=255)))throw std::invalid_argument("参考掩膜只能包含 0 和 255");
    int n=cv::countNonZero(valid);
    if(!n)throw std::invalid_argument("范围内没有有效像素");
    cv::Mat p=(prediction>0)&(valid>0),t=truth&(valid>0);
    int a=cv::countNonZero(p),b=cv::countNonZero(t),tp=cv::countNonZero(p&t);
    int fp=a-tp,fn=b-tp,tn=n-tp-fp-fn;
    double acc=double(tp+tn)/n,pe=(double(a)*b+double(n-a)*(n-b))/n/n;
    using survey::ratio;
    return {tp,fp,fn,tn,ratio(tp,tp+fp+fn),ratio(tp,a),ratio(tp,b),ratio(2.*tp,a+b),acc,ratio(acc-pe,1-pe)};
}
}
