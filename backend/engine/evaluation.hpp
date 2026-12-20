#pragma once
#include "../algorithms/survey_algorithms.hpp"
namespace audit {
inline cv::Mat zone(cv::Size size,const std::vector<cv::Point>& points){
    cv::Mat mask(size,CV_8U,cv::Scalar(points.empty()?255:0));
    if(points.empty())return mask;
    if(points.size()<3||points.size()>128)throw std::invalid_argument("范围需要 3 至 128 个顶点");
    for(auto p:points)if(!cv::Rect({},size).contains(p))throw std::invalid_argument("顶点超出影像范围");
    // Simple concave polygons are valid. Adjacent edges may share one endpoint.
    auto cross=[](cv::Point a,cv::Point b,cv::Point c){
        return (b-a).cross(c-a);
    };
    size_t n=points.size();
    if(cv::contourArea(points)==0)throw std::invalid_argument("范围面积为零");
    for(size_t i=0;i<n;++i){
        auto a=points[i],b=points[(i+1)%n],prev=points[(i+n-1)%n];
        if(a==b||(cross(prev,a,b)==0&&(prev-a).ddot(b-a)>0))
            throw std::invalid_argument("顶点重复或边界重叠");
        for(size_t j=i+2;j<n;++j){
            if(i==0&&j==n-1)continue;
            auto c=points[j],d=points[(j+1)%n];
            auto apart=[](int a,int b,int c,int d){
                return std::max(a,b)<std::min(c,d)||std::max(c,d)<std::min(a,b);
            };
            if(apart(a.x,b.x,c.x,d.x)||apart(a.y,b.y,c.y,d.y))continue;
            if(cross(a,b,c)*cross(a,b,d)<=0&&cross(c,d,a)*cross(c,d,b)<=0)
                throw std::invalid_argument("范围边界不能自交");
        }
    }
    cv::fillPoly(mask,std::vector<std::vector<cv::Point>>{points},255);
    return mask;
}
struct Cell {
    int valid=0,foreground=0;
    double coverage()const{return survey::ratio(foreground,valid);}
};
// Partition by integer endpoints to include every pixel exactly once.
inline std::array<Cell,9> grid(const cv::Mat& mask,const cv::Mat& valid){
    if(mask.empty()||mask.size()!=valid.size()||mask.type()!=CV_8U||valid.type()!=CV_8U)
        throw std::invalid_argument("空间网格不匹配");
    std::array<Cell,9> out{};
    for(int r=0;r<3;++r)for(int c=0;c<3;++c){
        cv::Rect box(cv::Point(mask.cols*c/3,mask.rows*r/3),
                     cv::Point(mask.cols*(c+1)/3,mask.rows*(r+1)/3));
        if(box.empty())continue;
        auto zone=valid(box)>0;
        out[r*3+c]={cv::countNonZero(zone),cv::countNonZero((mask(box)>0)&zone)};
    }
    return out;
}
struct Metrics{
    int tp,fp,fn,tn;
    double iou,precision,recall,f1,accuracy,kappa;
    double specificity()const{return survey::ratio(tn,double(tn)+fp);}
    double balanced()const{return (recall+specificity())/2;}
    double mcc()const{
        double denom=std::sqrt(double(tp+fp)*(tp+fn)*(tn+fp)*(tn+fn));
        return survey::ratio(double(tp)*tn-double(fp)*fn,denom);
    }
};
inline Metrics evaluate(const cv::Mat& prediction,const cv::Mat& truth,const cv::Mat& valid){
    if(prediction.empty()||prediction.size()!=truth.size()||truth.size()!=valid.size()||
        truth.type()!=CV_8U||prediction.type()!=CV_8U||valid.type()!=CV_8U)
        throw std::invalid_argument("掩膜网格不匹配");
    if(cv::countNonZero((truth!=0)&(truth!=255)&(valid>0)))throw std::invalid_argument("参考掩膜只能包含 0 和 255");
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
