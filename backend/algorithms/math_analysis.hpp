#pragma once
#include <json.hpp>
#include "survey_algorithms.hpp"
#include <set>
#include <optional>
#include <cstring>
namespace remote {
using Json=nlohmann::json;
class MathematicalAnalysis {
public:
    // Equally spaced weekly samples. Extend endpoints, interpolate internal gaps.
    static Json weekly(const Json& rows){
        Json output=Json::array();
        for(auto& row:rows){
            if(!row.is_array()||row.size()!=8)throw std::invalid_argument("需要八周观测");
            std::array<double,8> values{};
            int last=-1,n=0;
            for(int j=0;j<8;j++)if(!row.at(j).is_null()){
                double value=row.at(j);
                values[j]=value;
                for(int k=last+1;k<j;k++)
                    values[k]=last<0?value:values[last]+(value-values[last])*(k-last)/(j-last);
                last=j;n++;
            }
            if(n<6)throw std::invalid_argument("有效观测周数不足六周");
            std::fill(values.begin()+last+1,values.end(),values[last]);
            output.push_back(values);
        }
        return output;
    }
    static std::string grade(const std::string& bytes,const std::array<double,3>& cuts,std::array<int,4>& counts){
        if(!(cuts[0]<cuts[1]&&cuts[1]<cuts[2])||bytes.empty()||bytes.size()%sizeof(float))
            throw std::invalid_argument("分级参数错误");
        std::string result(bytes.size()/sizeof(float),char(255));
        for(size_t i=0;i<result.size();i++){
            float value;
            std::memcpy(&value,bytes.data()+sizeof(float)*i,sizeof(float));
            if(!std::isfinite(value))continue;
            auto level=std::upper_bound(cuts.begin(),cuts.end(),value)-cuts.begin();
            result[i]=static_cast<char>(level);
            counts[level]++;
        }
        return result;
    }
    static Json fit(const Json& input){
        using namespace survey;
        auto mode=input.value("mode","joint");
        if(mode!="class"&&mode!="yield"&&mode!="joint")throw std::invalid_argument("未知分析模式");
        bool regression=mode=="yield";
        std::vector<Plot> plots;
        std::set<std::string> ids;
        for(const auto& item:input.at("plots")){
            Plot p;
            p.id=item.at("id");
            p.crop=item.at("label");
            if(regression&&p.crop.empty())throw std::invalid_argument("估产必须提供作物类别");
            p.test=item.contains("test")?item.at("test").get<bool>():
                (regression?item.at("yield").is_null():p.crop.empty());
            p.yield=item.at("yield").is_null()?NAN:item.at("yield").get<double>();
            p.ndvi=item.at("x").get<Series>();
            if(p.id.empty()||(!item.at("yield").is_null()&&(!std::isfinite(p.yield)||p.yield<0))||!ids.insert(p.id).second||p.ndvi.empty()||p.ndvi.size()>512||
               (!plots.empty()&&p.ndvi.size()!=plots.front().ndvi.size())||
               (!p.test&&p.crop.empty())||plots.size()>=5000)
                throw std::invalid_argument("地块编号重复、标签缺失或特征长度异常");
            plots.push_back(std::move(p));
        }
        CropModel model(plots,regression);
        std::optional<DecisionTree> tree;
        std::optional<RandomForest> forest;
        std::optional<RidgeYield> ridge;
        const bool compare=input.value("compare",false);
        if(!regression){
            tree.emplace(plots);
            if(compare)forest.emplace(plots);
        }
        if(compare&&mode!="class")ridge.emplace(plots);
        int k=input.value("k",3);
        if(k<1||k>31)throw std::invalid_argument("K 应为 1 到 31");
        Json predictions=Json::array();
        for(auto& p:plots)if(p.test){
            auto label=regression?p.crop:model.classify(p.ndvi,0);
            Json out={{"id",p.id},{"label",label},{"yield",model.predict(p.ndvi,label,true)},
                      {"linear",model.predict(p.ndvi,label,false)},{"distances",model.distances(p.ndvi)},
                      {"coefficients",model.coefficients(label)}};
            if(!regression){
                out["tree"]=tree->classify(p.ndvi);
                if(forest){
                    out["forest"]=forest->classify(p.ndvi);
                    if(model.samples()>=k)out["weighted"]=model.classify(p.ndvi,k,true);
                }
                if(model.samples()>=k)out["knn"]=model.classify(p.ndvi,k);
            }
            auto f=features(p.ndvi,true);
            out["mean"]=f[1];
            out["peak"]=f[2];
            if(ridge)out["ridge"]=ridge->predict(p.ndvi,label);
            predictions.push_back(out);
        }
        if(predictions.empty())throw std::invalid_argument("请指定待预测地块");
        return predictions;
    }
    static Json barley(const Json& rows){
        using Key=std::pair<std::string,std::string>;
        std::map<Key,std::map<int,double>> paired;
        if(!rows.is_array()||rows.empty())throw std::invalid_argument("缺少大麦试验记录");
        for(auto& r:rows){
            Key key{r.at("site").get<std::string>(),r.at("variety").get<std::string>()};
            int year=r.at("year");
            double value=r.at("yield");
            if((year!=1931&&year!=1932)||value<0||!paired[key].emplace(year,value).second)
                throw std::invalid_argument("年份、实测值异常或记录重复");
        }
        Json result=Json::array();
        for(auto& [key,v]:paired){
            if(v.size()!=2)throw std::invalid_argument("缺少跨年对照");
            result.push_back({key.first,key.second,v.at(1931),v.at(1932),v.at(1931)-v.at(1932)});
        }
        return result;
    }
    static Json errors(const Json& rows){
        survey::Errors metrics;
        for(const auto& r:rows)if(!r.at(0).is_null()&&!r.at(1).is_null())
            metrics.add(r.at(0),r.at(1));
        return {{"count",metrics.n},{"mae",survey::ratio(metrics.absolute,metrics.n)},
            {"rmse",std::sqrt(survey::ratio(metrics.squared,metrics.n))},{"r2",metrics.r2()}};
    }
    static Json ols(const Json& rows){
        std::vector<cv::Vec3d> features;
        std::vector<double> observed;
        for(auto& r:rows)if(!r.at(3).get<bool>()){
            features.emplace_back(1.,r.at(0).get<double>(),r.at(1).get<double>());
            observed.push_back(r.at(2));
        }
        if(features.size()<3)throw std::invalid_argument("有效训练样本不足");
        cv::Mat x=cv::Mat(features).reshape(1),coef,sigma;
        cv::SVD::compute(x,sigma);
        if(sigma.at<double>(2)<=sigma.at<double>(0)*1e-12||
           !cv::solve(x,cv::Mat(observed),coef,cv::DECOMP_SVD))
            throw std::invalid_argument("特征矩阵秩不足");
        Json pairs=Json::array();
        for(auto& r:rows)if(r.at(3).get<bool>()){
            double y=coef.at<double>(0)+coef.at<double>(1)*r.at(0).get<double>()+coef.at<double>(2)*r.at(1).get<double>();
            pairs.push_back({r.at(2),y});
        }
        if(pairs.empty())throw std::invalid_argument("缺少留出样本");
        return errors(pairs);
    }
    static Json components(const cv::Mat& mask){
        cv::Mat labels,stats,centers;
        auto n=cv::connectedComponentsWithStats(mask,labels,stats,centers,8);
        std::vector<int> order(n-1);
        std::iota(order.begin(),order.end(),1);
        std::partial_sort(order.begin(),order.begin()+std::min(3,n-1),order.end(),
            [&](int a,int b){return stats.at<int>(a,4)>stats.at<int>(b,4);});
        Json boxes=Json::array();
        for(int j=0;j<std::min(3,n-1);j++){
            auto p=stats.ptr<int>(order[j]);
            boxes.push_back({p[0],p[1],p[2],p[3],p[4]});
        }
        Json areas=Json::array();
        for(int i=1;i<n&&i<=10000;i++)areas.push_back(stats.at<int>(i,4));
        auto total=cv::countNonZero(mask);
        return {{"total",total},{"coverage",survey::ratio(total,double(mask.total()))},{"regions",n-1},{"areas",areas},{"boxes",boxes}};
    }
};
}
