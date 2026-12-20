#pragma once
#include "image_engine.hpp"
#include "../gis/geodata.hpp"
#include <stdexcept>
#include <memory>
namespace remote {
class RemoteImage {
    std::string date_,original_,preview_;
    mutable cv::Mat pixels_;
    mutable std::unique_ptr<GeoRaster> raster_;
public:
    RemoteImage(std::string date,std::string original,std::string preview)
        :date_(std::move(date)),original_(std::move(original)),preview_(std::move(preview)){}
    const std::string& date()const{return date_;}
    const cv::Mat& pixels()const{
        if(pixels_.empty())pixels_=ImageEngine::decode(preview_);
        return pixels_;
    }
    const GeoRaster& raster()const{
        if(!raster_)raster_=std::make_unique<GeoRaster>(original_);
        return *raster_;
    }
    cv::Mat segment(Model model)const{return ImageEngine::segment(model,pixels());}
};
}
