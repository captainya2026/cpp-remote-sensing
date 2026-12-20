#pragma once
#include <json.hpp>
#include <stdexcept>
#include <vector>
namespace audit {
inline nlohmann::json classification(const nlohmann::json& matrix){
    using Json=nlohmann::json;
    size_t n=matrix.size();
    if(!matrix.is_array()||n<2||n>256)throw std::invalid_argument("类别数应为 2 到 256");
    std::vector<long long> actual(n),predicted(n),hits(n),largest(n);
    std::vector<size_t> confused(n);
    long long total=0,correct=0;
    for(size_t i=0;i<n;++i){
        const auto& row=matrix.at(i);
        if(!row.is_array()||row.size()!=n)throw std::invalid_argument("混淆矩阵必须为方阵");
        for(size_t j=0;j<n;++j){
            if(!row[j].is_number_integer()||row[j]<0||row[j]>2147483647)
                throw std::invalid_argument("矩阵计数无效");
            auto v=row[j].get<long long>();
            total+=v;
            actual[i]+=v;
            predicted[j]+=v;
            if(i==j){hits[i]=v;correct+=v;}
            else if(v>largest[i]){largest[i]=v;confused[i]=j;}
        }
    }
    if(!total)throw std::invalid_argument("没有验证样本");
    Json rows=Json::array();
    double macro=0;
    int included=0;
    for(size_t i=0;i<n;++i){
        auto denom=actual[i]+predicted[i];
        Json f1=nullptr;
        if(denom){
            f1=2.*hits[i]/denom;
            macro+=f1.get<double>();
            ++included;
        }
        rows.push_back({{"support",actual[i]},{"errors",actual[i]-hits[i]},
            {"precision",predicted[i]?Json(double(hits[i])/predicted[i]):Json(nullptr)},
            {"recall",actual[i]?Json(double(hits[i])/actual[i]):Json(nullptr)},
            {"f1",f1},{"confused",largest[i]?Json(confused[i]):Json(nullptr)},{"mistakes",largest[i]}});
    }
    return {{"rows",rows},{"accuracy",double(correct)/total},{"macroF1",macro/included},{"count",total}};
}
}
