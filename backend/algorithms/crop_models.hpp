#pragma once
#include <opencv2/core.hpp>
#include <numeric>
#include <algorithm>
#include <map>
#include <random>
#include <cmath>
#include <string>
#include <vector>
#include <stdexcept>
namespace survey {
using Series=std::vector<double>;
struct Plot {
    std::string id,crop;
    double yield;
    bool test;
    Series ndvi;
};
inline double distance(const Series& a,const Series& b) {
    if(a.size()!=b.size())throw std::invalid_argument("特征维度不一致");
    double sum=0;
    for(size_t j=0;j<a.size();j++) sum+=std::pow(a[j]-b[j],2);
    return sum;
}
inline Series features(const Series& v,bool peak) {
    if(v.empty())throw std::invalid_argument("缺少时序特征");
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
            if(p.crop.empty()||p.ndvi.empty()||(!train.empty()&&p.ndvi.size()!=train.front().ndvi.size()))
                throw std::invalid_argument("训练标签或特征长度异常");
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
    std::string classify(const Series& x,int k,bool weighted=false) const {
        if(k<0)throw std::invalid_argument("K 不可为负数");
        std::vector<std::pair<double,std::string>> neighbors;
        if(k==0)for(auto& [label,c]:centers)neighbors.emplace_back(distance(c,x),label);
        else for(auto& p:train)neighbors.emplace_back(distance(p.ndvi,x),p.crop);
        std::sort(neighbors.begin(),neighbors.end());
        if(k==0)return neighbors.front().second;
        if(k>static_cast<int>(train.size()))throw std::invalid_argument("K 超过训练地块数量");
        std::map<std::string,double> votes;
        for(int i=0;i<k;++i){
            auto& [d,label]=neighbors[i];
            // Exact matches take precedence over all nonzero distances.
            if(weighted&&neighbors[0].first==0&&d>0)break;
            votes[label]+=weighted&&d>0?1/std::sqrt(d):1;
        }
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
    int build(std::vector<const Plot*> set,int depth,std::mt19937* rng){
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
        std::vector<size_t> columns(set[0]->ndvi.size());
        std::iota(columns.begin(),columns.end(),0);
        if(rng){
            std::shuffle(columns.begin(),columns.end(),*rng);
            columns.resize(static_cast<size_t>(std::sqrt(columns.size())));
        }
        for(size_t j:columns){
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
            n.left=build(left,depth+1,rng);
            n.right=build(right,depth+1,rng);
            nodes[index]=n;
        }
        return index;
    }
public:
    explicit DecisionTree(const std::vector<Plot>& all,std::mt19937* rng=nullptr){
        std::vector<const Plot*> train;
        for(auto& p:all)if(!p.test)train.push_back(&p);
        if(train.empty())throw std::invalid_argument("没有训练地块");
        if(rng){
            auto pool=train;
            std::uniform_int_distribution<size_t> sample(0,pool.size()-1);
            for(auto& p:train)p=pool[sample(*rng)];
        }
        build(train,0,rng);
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

class RandomForest {
    std::vector<DecisionTree> trees;
public:
    explicit RandomForest(const std::vector<Plot>& plots){
        std::mt19937 rng(42);
        for(int i=0;i<15;++i)trees.emplace_back(plots,&rng);
    }
    std::string classify(const Series& x)const{
        std::map<std::string,int> votes;
        for(auto& tree:trees)++votes[tree.classify(x)];
        return std::max_element(votes.begin(),votes.end(),
            [](const auto& a,const auto& b){return a.second<b.second;})->first;
    }
};

// Center features before regularizing so the intercept stays unpenalized.
class RidgeYield {
    struct Fit {
        cv::Vec2d center{},slope{};
        double base=0;
    };
    std::map<std::string,Fit> fitted;
    static cv::Vec2d point(const Series& x){
        auto f=features(x,true);
        return {f[1],f[2]};
    }
public:
    explicit RidgeYield(const std::vector<Plot>& plots){
        std::map<std::string,std::vector<const Plot*>> groups;
        for(auto& p:plots)if(!p.test&&std::isfinite(p.yield)&&p.yield>=0)
            groups[p.crop].push_back(&p);
        for(auto& [label,rows]:groups){
            if(rows.size()<4)continue;
            Fit fit;
            for(auto p:rows){
                fit.center+=point(p->ndvi);
                fit.base+=p->yield;
            }
            fit.center*=1.0/rows.size();
            fit.base/=rows.size();
            cv::Matx22d lhs=cv::Matx22d::eye()*0.01;
            cv::Vec2d rhs(0,0);
            for(auto p:rows){
                auto x=point(p->ndvi)-fit.center;
                for(int i=0;i<2;++i){
                    rhs[i]+=x[i]*(p->yield-fit.base);
                    for(int j=0;j<2;++j)lhs(i,j)+=x[i]*x[j];
                }
            }
            if(cv::solve(lhs,rhs,fit.slope,cv::DECOMP_CHOLESKY))fitted.emplace(label,fit);
        }
    }
    double predict(const Series& x,const std::string& label)const{
        auto it=fitted.find(label);
        if(it==fitted.end())return NAN;
        const auto& fit=it->second;
        double y=fit.base+fit.slope.dot(point(x)-fit.center);
        return y>=0?y:NAN;
    }
};
}
