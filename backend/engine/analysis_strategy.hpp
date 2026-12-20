#pragma once
#include "../database/database.hpp"
#include <json.hpp>
#include <opencv2/core.hpp>
namespace remote {
struct AnalysisOutput {
    nlohmann::json detail;
    std::string png;
    cv::Mat mask;
};
struct AnalysisInput {
    Database* db=nullptr;
    nlohmann::json args;
    cv::Mat pixels;
    int minimum=8;
    int* regions=nullptr;
};
class AnalysisStrategy {
public:
    virtual ~AnalysisStrategy()=default;
    virtual AnalysisOutput run(const AnalysisInput& input)const=0;
    static const AnalysisStrategy& forCase(const std::string& kind);
};
}
