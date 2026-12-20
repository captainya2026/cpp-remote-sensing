#pragma once
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
#include <random>
#include <string>
#include <vector>
#include <stdexcept>

namespace survey {
struct Regions {
    int count=0, largest=0;
    long long pixels=0;
    double perimeter=0;
};

// Eight-connected regions; exposed pixel edges give raster perimeter.
inline Regions regions(cv::Mat& mask,int minimum) {
    cv::Mat seen=cv::Mat::zeros(mask.size(),CV_8U);
    Regions stats;
    std::vector<cv::Point> queue;
    auto inside=[&](int x,int y) {
        return x>=0 && y>=0 && x<mask.cols && y<mask.rows && mask.at<uchar>(y,x);
    };
    for(int y=0;y<mask.rows;y++) for(int x=0;x<mask.cols;x++) {
        if(!inside(x,y)||seen.at<uchar>(y,x)) continue;
        queue.clear();
        queue.emplace_back(x,y);
        seen.at<uchar>(y,x)=1;
        int edges=0;
        for(size_t i=0;i<queue.size();i++) {
            auto p=queue[i];
            for(int dy=-1;dy<=1;dy++) for(int dx=-1;dx<=1;dx++) {
                int u=p.x+dx,v=p.y+dy;
                if(!inside(u,v)) {
                    if(std::abs(dx)+std::abs(dy)==1) ++edges;
                } else if(!seen.at<uchar>(v,u)) {
                    seen.at<uchar>(v,u)=1;
                    queue.emplace_back(u,v);
                }
            }
        }
        int n=static_cast<int>(queue.size());
        if(n<minimum) {
            for(auto p:queue) mask.at<uchar>(p)=0;
        } else {
            stats.count++;
            stats.largest=std::max(n,stats.largest);
            stats.pixels+=n;
            stats.perimeter+=edges;
        }
    }
    return stats;
}

inline Regions clean(cv::Mat& mask,int minimum,int radius,int holes) {
    if(radius) cv::morphologyEx(mask,mask,cv::MORPH_CLOSE,
        cv::getStructuringElement(cv::MORPH_ELLIPSE,{2*radius+1,2*radius+1}));
    if(holes) {
        cv::Mat padded;
        cv::copyMakeBorder(mask,padded,1,1,1,1,cv::BORDER_CONSTANT,0);
        cv::floodFill(padded,{0,0},cv::Scalar(255));
        cv::Mat cavities=padded(cv::Rect(1,1,mask.cols,mask.rows))==0;
        cv::Mat large=cavities.clone();
        regions(large,holes+1);
        mask.setTo(255,cavities!=large);
    }
    return regions(mask,minimum);
}

inline double ratio(double n,double d) {return d>0?n/d:NAN;}
struct Quality {
    int tp,fp,fn,tn;
    std::array<double,5> measures() const {
        return {ratio(tp+tn,tp+tn+fp+fn),ratio(tp,tp+fp),ratio(tp,tp+fn),
                ratio(2.*tp,2.*tp+fp+fn),ratio(tp,tp+fp+fn)};
    }
};
inline Quality compare(const cv::Mat& a,const cv::Mat& ref) {
    int tp=cv::countNonZero(a&ref);
    int fp=cv::countNonZero(a)-tp,fn=cv::countNonZero(ref)-tp;
    return {tp,fp,fn,static_cast<int>(a.total())-tp-fp-fn};
}

struct Errors {
    int n=0;
    double absolute=0,squared=0,total=0,sum2=0;
    void add(double y,double estimate) {
        if(!std::isfinite(y)||!std::isfinite(estimate))return;
        ++n;
        absolute+=std::abs(y-estimate);
        squared+=std::pow(y-estimate,2);
        total+=y; sum2+=y*y;
    }
    double r2()const{return n?1-ratio(squared,sum2-total*total/n):NAN;}
};
}

#include "crop_models.hpp"
