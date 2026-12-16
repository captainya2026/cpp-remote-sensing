#pragma once
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <numeric>
#include <queue>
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

using Series=std::vector<double>;
struct Plot {
    std::string id,crop;
    double yield;
    bool test;
    Series ndvi;
};
inline double distance(const Series& a,const Series& b) {
    double sum=0;
    for(size_t j=0;j<a.size();j++) sum+=std::pow(a[j]-b[j],2);
    return sum;
}
inline Series features(const Series& v,bool peak) {
    Series f={1.,std::accumulate(v.begin(),v.end(),0.)/v.size()};
    if(peak) f.push_back(*std::max_element(v.begin(),v.end()));
    return f;
}
class CropModel {
    std::map<std::string,Series> centers;
    std::vector<Plot> train;
    std::map<std::pair<std::string,bool>,cv::Mat> weights;
public:
    explicit CropModel(const std::vector<Plot>& plots,bool regression=false) {
        std::map<std::string,int> sizes;
        for(const auto& p:plots) if(!p.test) {
            train.push_back(p);
            auto& c=centers[p.crop];
            c.resize(p.ndvi.size());
            for(size_t i=0;i<c.size();++i)c[i]+=p.ndvi[i];
            ++sizes[p.crop];
        }
        if(centers.empty()||(!regression&&centers.size()<2))throw std::invalid_argument("至少需要两类训练作物");
        for(auto& [label,center]:centers) {
            for(double& n:center)n/=sizes[label];
            for(bool peak:{false,true}) {
                cv::Mat X,Y;
                for(auto& p:train)if(p.crop==label && std::isfinite(p.yield) && p.yield>=0) {
                    cv::Mat row=cv::Mat(features(p.ndvi,peak)).t();
                    X.push_back(row);
                    Y.push_back(p.yield);
                }
                if(X.rows<4)continue;
                cv::Mat singular;
                cv::SVD::compute(X,singular);
                if(singular.at<double>(X.cols-1)<1e-9)continue;
                cv::solve(X,Y,weights[{label,peak}],cv::DECOMP_SVD);
            }
        }
    }
    int samples()const{return static_cast<int>(train.size());}
    std::map<std::string,double> distances(const Series& x)const{
        std::map<std::string,double> out;
        for(const auto& [label,c]:centers)out[label]=std::sqrt(distance(x,c));
        return out;
    }
    Series coefficients(const std::string& label)const{
        auto it=weights.find({label,true});
        if(it==weights.end())return {};
        auto ptr=it->second.ptr<double>();
        return Series(ptr,ptr+it->second.total());
    }
    std::string classify(const Series& x,int k) const {
        std::vector<std::pair<double,std::string>> neighbors;
        if(k==0)for(auto& [label,c]:centers)neighbors.emplace_back(distance(c,x),label);
        else for(auto& p:train)neighbors.emplace_back(distance(p.ndvi,x),p.crop);
        std::sort(neighbors.begin(),neighbors.end());
        if(k==0)return neighbors.front().second;
        if(k>static_cast<int>(train.size()))throw std::invalid_argument("K 超过训练地块数量");
        std::map<std::string,int> votes;
        for(int i=0;i<k;++i)++votes[neighbors[i].second];
        auto best=neighbors.front().second;
        for(int i=1;i<k;++i)if(votes[neighbors[i].second]>votes[best])best=neighbors[i].second;
        return best;
    }
    double predict(const Series& x,const std::string& crop,bool peak) const {
        auto it=weights.find({crop,peak});
        if(it==weights.end())return NAN;
        double value=it->second.dot(cv::Mat(features(x,peak)));
        return value>=0?value:NAN;
    }
};
// A bounded CART tree. Each split minimizes weighted Gini impurity.
class DecisionTree {
    struct Node {
        std::string label;
        int feature=-1,left=-1,right=-1;
        double threshold=0;
    };
    std::vector<Node> nodes;
    int build(std::vector<const Plot*> set,int depth){
        std::map<std::string,int> freq;
        for(auto p:set)++freq[p->crop];
        Node n;
        int most=0;
        double squares=0;
        for(auto& [label,count]:freq){
            if(count>most){most=count;n.label=label;}
            squares+=double(count)*count;
        }
        int index=static_cast<int>(nodes.size());
        nodes.push_back(n);
        if(depth>=6||freq.size()<2||set.size()<4)return index;
        double best=squares/set.size();
        for(size_t j=0;j<set[0]->ndvi.size();++j){
            std::sort(set.begin(),set.end(),[j](auto a,auto b){return a->ndvi[j]<b->ndvi[j];});
            std::map<std::string,int> prefix;
            double left=0,right=squares;
            for(size_t i=1;i<set.size();++i){
                auto& label=set[i-1]->crop;
                int before=prefix[label]++;
                left+=2*before+1;
                right-=2*(freq[label]-before)-1;
                if(i<2||set.size()-i<2||set[i-1]->ndvi[j]==set[i]->ndvi[j])continue;
                double score=left/i+right/(set.size()-i);
                if(score>best+1e-9){
                    best=score;
                    n.feature=static_cast<int>(j);
                    n.threshold=set[i-1]->ndvi[j];
                }
            }
        }
        if(n.feature>=0){
            std::vector<const Plot*> left,right;
            for(auto p:set)(p->ndvi[n.feature]<=n.threshold?left:right).push_back(p);
            n.left=build(left,depth+1);
            n.right=build(right,depth+1);
            nodes[index]=n;
        }
        return index;
    }
public:
    explicit DecisionTree(const std::vector<Plot>& all){
        std::vector<const Plot*> train;
        for(auto& p:all)if(!p.test)train.push_back(&p);
        if(train.empty())throw std::invalid_argument("没有训练地块");
        build(train,0);
    }
    std::string classify(const Series& x)const{
        int i=0;
        while(nodes[i].feature>=0){
            auto& n=nodes[i];
            i=x.at(n.feature)<=n.threshold?n.left:n.right;
        }
        return nodes[i].label;
    }
};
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
