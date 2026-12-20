#pragma once
#include "../core/worker_pool.hpp"
namespace analysis {
class SpectralEngine {

    using Clock=std::chrono::steady_clock;
public:
    enum Index {ExG,NDVI,NDWI,GNDVI,SAVI};
    using Pixel=std::array<float,4>; // R G B NIR, scaled to reflectance or relative brightness
    struct Result {
        std::vector<float> values;
        std::array<double,4> ms{};
        bool identical=true;
    };
    static float evaluate(Index op,const Pixel& p){
        auto [r,g,b,n]=p;
        float bottom=0,numerator=0;
        switch(op){
            case ExG:return 2*g-r-b;
            case NDVI:numerator=n-r;bottom=n+r;break;
            case NDWI:numerator=g-n;bottom=g+n;break;
            case GNDVI:numerator=n-g;bottom=g+n;break;
            case SAVI:numerator=1.5f*(n-r);bottom=n+r+.5f;break;
        }
        return bottom>0?numerator/bottom:NAN;
    }
    Result run(Index op,const std::vector<Pixel>& input){
        Result result;
        auto& serial=result.values;
        serial.resize(input.size());
        std::vector<float> parallel(input.size());
        for(int test=0;test<4;test++){
            int threads=1<<test;
            auto& output=test?parallel:serial;
            auto part=[&](int i){
                auto end=input.size()*(i+1)/threads;
                for(size_t j=input.size()*i/threads;j<end;++j)output[j]=evaluate(op,input[j]);
            };
            std::array<double,3> times;
            for(double& elapsed:times){
                auto start=Clock::now();
                if(test)pool().split(threads,part);else part(0);
                elapsed=std::chrono::duration<double,std::milli>(Clock::now()-start).count();
            }
            std::sort(times.begin(),times.end());
            result.ms[test]=times[1];
            if(test)result.identical &= std::equal(serial.begin(),serial.end(),parallel.begin(),
                [](float a,float b){return a==b||(std::isnan(a)&&std::isnan(b));});
        }
        return result;
    }
};
}
