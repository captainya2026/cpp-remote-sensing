#pragma once
#include "math_analysis.hpp"
#include "geodata.hpp"
#include "database.hpp"
#include <filesystem>
#include <fstream>
#include <map>

namespace remote {
// Shared local storage avoids sending a full season of raster data as JSON.
class BatchInput {
    std::ifstream stream;
    size_t length;
public:
    explicit BatchInput(const Json& request){
        auto key=request.at("key").get<std::string>();
        if(key.size()!=32||key.find_first_not_of("0123456789abcdef")!=std::string::npos)
            throw std::invalid_argument("无效输入编号");
        auto path=std::filesystem::path(REMOTE_WEB_DIR).parent_path()/"build"/"inputs"/(key+".bin");
        if(std::filesystem::is_symlink(path))throw std::invalid_argument("不支持链接文件");
        stream.open(path,std::ios::binary|std::ios::ate);
        if(!stream||stream.tellg()<=0||stream.tellg()>512LL*1024*1024)
            throw std::invalid_argument("输入文件不可用或超过 512 MB");
        length=static_cast<size_t>(stream.tellg());
        stream.seekg(0);
        stream.exceptions(std::ios::failbit|std::ios::badbit);
    }

    Json indices(const Json& request){
        std::string bytes(length,'\0');
        stream.read(bytes.data(),length);
        GeoRaster raster(std::move(bytes));
        auto& plots=request.at("plots");
        if(!raster.referenced||!plots.is_object()||plots.empty()||plots.size()>5000)
            throw std::invalid_argument("缺少坐标信息或地块数量无效");
        Json result;
        for(auto& [key,geometry]:plots.items()){
            double value=raster.medianIndex(geometry.dump(),request.at("red"),request.at("nir"));
            if(!std::isfinite(value))throw std::invalid_argument("地块 "+key+" 缺少有效观测");
            result[key]=value;
        }
        return result;
    }

    // Winnipeg, optical features f99..f174. Positive label for train, negative for holdout.
    Json classify(){
        constexpr int D=76,K=7;
        using Row=std::array<double,D>;
        Row mean{},variance{},x{};
        std::array<Row,K> centers{};
        std::array<int,K> count{};
        std::array<std::array<int,K>,K> matrix{};
        constexpr size_t stride=(D+1)*sizeof(double);
        if(length%stride)throw std::invalid_argument("样本长度错误");
        int train=0,test=0,correct=0;
        for(int pass=0;pass<2;++pass){
            stream.seekg(0);
            for(size_t i=0;i<length/stride;i++){
                double label;
                stream.read(reinterpret_cast<char*>(&label),sizeof label);
                stream.read(reinterpret_cast<char*>(x.data()),sizeof x);
                if(!(std::abs(label)>=1&&std::abs(label)<=K&&label==std::floor(label)))
                    throw std::invalid_argument("作物标签无效");
                if((label<0)!=bool(pass))continue;
                int c=int(std::abs(label))-1;
                for(double v:x)if(!std::isfinite(v))throw std::invalid_argument("特征缺失");
                if(!pass){
                    ++train;++count[c];
                    for(int j=0;j<D;j++){
                        double delta=x[j]-mean[j];
                        mean[j]+=delta/train;
                        variance[j]+=delta*(x[j]-mean[j]);
                        centers[c][j]+=(x[j]-centers[c][j])/count[c];
                    }
                }else{
                    int best=0;
                    double nearest=INFINITY;
                    for(int k=0;k<K;k++){
                        double distance=0;
                        for(int j=0;j<D;j++){
                            double delta=x[j]-centers[k][j];
                            distance+=delta*delta/(variance[j]>0?variance[j]/(train-1):1);
                        }
                        if(distance<nearest){nearest=distance;best=k;}
                    }
                    matrix[c][best]++;test++;correct+=best==c;
                }
            }
            if(std::find(count.begin(),count.end(),0)!=count.end())throw std::invalid_argument("缺少训练类别");
        }
        if(!test)throw std::invalid_argument("缺少测试集");
        return {{"matrix",matrix},{"labels",{1,2,3,4,5,6,7}},{"classes",K},{"train",train},
                {"test",test},{"accuracy",double(correct)/test}};
    }
};
}
