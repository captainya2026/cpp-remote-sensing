#pragma once
#include <opencv2/core.hpp>
#include <string>
#include <array>
namespace remote {
class GeoRaster {
    void* ds=nullptr;
    std::string key;
    std::string bytes;
    void init();
public:
    explicit GeoRaster(std::string data);
    GeoRaster(const GeoRaster&)=delete;
    ~GeoRaster();
    cv::Size size;
    int bands=0;
    std::array<double,6> affine{};
    std::string crs;
    bool referenced=false;
    cv::Mat band(int index)const;
    cv::Mat rasterize(const std::string& geometry)const;
    static bool validGeometry(const std::string& geometry);
    cv::Mat valid()const;
    cv::Mat stretched(int red,int green,int blue)const;
    std::array<double,2> world(double x,double y)const;
    bool byteRgb()const;
    cv::Mat rgb()const;
    cv::Mat align(const GeoRaster& source,const cv::Mat& mask)const;
    std::string alignedTiff(const GeoRaster& source)const;
    cv::Mat worldcover()const;
    double medianIndex(const std::string& geojson,int red,int nir)const;
    std::array<double,4> extent()const;
    double pixelArea()const;
};
}
