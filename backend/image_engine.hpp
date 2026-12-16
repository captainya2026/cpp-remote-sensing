#pragma once
#include <opencv2/core.hpp>
#include <string>
namespace remote {
enum class Model { Building, Road, LandCover, Scene };
class ImageEngine {
public:
    static cv::Mat forward(Model model,const cv::Mat& tensor);
    static cv::Mat segment(Model model,const cv::Mat& bgr);
    static cv::Mat clean(cv::Mat mask,int radius,int minimum,int* count=nullptr);
    static cv::Mat decode(const std::string& bytes);
    static std::string png(const cv::Mat& image);
};
}
