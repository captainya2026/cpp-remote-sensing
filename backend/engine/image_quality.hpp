#pragma once
#include "remote_image.hpp"
#include <opencv2/imgproc.hpp>
#include <json.hpp>
#include <array>
#include <cmath>

namespace remote {
class ImageQuality {
public:
    // Brightness statistics use the displayed RGB stretch. Never infer
    // NoData from black pixels or count padded boundaries as sharp edges.
    static nlohmann::json measure(const cv::Mat& pixels,const cv::Mat& valid={}){
        if(pixels.empty()||pixels.type()!=CV_8UC3||
           (!valid.empty()&&(valid.size()!=pixels.size()||valid.type()!=CV_8UC1)))
            throw std::invalid_argument("无效预览或掩膜尺寸");
        cv::Mat gray;
        cv::cvtColor(pixels,gray,cv::COLOR_BGR2GRAY);
        std::array<size_t,256> histogram{};
        size_t count=0,dark=0,bright=0;
        for(int y=0;y<gray.rows;++y){
            auto row=gray.ptr<uchar>(y);
            auto mask=valid.empty()?nullptr:valid.ptr<uchar>(y);
            for(int x=0;x<gray.cols;++x){
                if(mask&&!mask[x])continue;
                ++count;
                ++histogram[row[x]];
                dark+=row[x]<=5;
                bright+=row[x]>=250;
            }
        }
        if(count==0)throw std::invalid_argument("没有有效像素");
        double entropy=0;
        for(auto n:histogram)if(n){
            double p=double(n)/count;
            entropy-=p*std::log2(p);
        }
        cv::Scalar mean,sd;
        cv::meanStdDev(gray,mean,sd,valid);
        nlohmann::json result={{"width",gray.cols},{"height",gray.rows},{"mean",mean[0]},
            {"contrast",sd[0]},{"entropy",entropy},{"dark",double(dark)/count},
            {"bright",double(bright)/count},{"sharpness",nullptr},{"validFraction",nullptr}};
        cv::Mat inner;
        if(!valid.empty()){
            result["validFraction"]=double(count)/gray.total();
            cv::erode(valid,inner,cv::Mat());
            if(!cv::countNonZero(inner))return result;
        }
        cv::Mat laplacian;
        cv::Laplacian(gray,laplacian,CV_32F);
        cv::meanStdDev(laplacian,mean,sd,inner);
        result["sharpness"]=sd[0]*sd[0];
        return result;
    }
    static nlohmann::json inspect(const RemoteImage& image){
        const auto& pixels=image.pixels();
        cv::Mat valid;
        nlohmann::json metadata={{"bands",nullptr},{"referenced",nullptr}};
        try{
            const auto& raster=image.raster();
            metadata["bands"]=raster.bands;
            metadata["referenced"]=raster.referenced;
            if(raster.size==pixels.size())valid=raster.valid();
        }catch(const std::runtime_error&){ /* RGB preview can still be inspected. */ }
        catch(const std::invalid_argument&){}
        auto report=measure(pixels,valid);
        report.update(metadata);
        return report;
    }
};
}
