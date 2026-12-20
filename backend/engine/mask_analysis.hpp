#pragma once
#include <opencv2/core.hpp>
#include <array>
#include <stdexcept>

struct MaskComparison {
    cv::Mat classes;
    std::array<int,4> counts{};
    int shared_regions = 0;
};
MaskComparison compare_masks(const cv::Mat& first,const cv::Mat& second);
