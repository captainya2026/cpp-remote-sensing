#pragma once
#include <array>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <future>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>
#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

namespace analysis {
class WorkerPool {
    std::mutex mutex;
    std::condition_variable wake;
    std::queue<std::packaged_task<void()>> pending;
    std::vector<std::thread> workers;
    bool stopping=false;
    void worker(){
        for(;;){
            std::unique_lock<std::mutex> lock(mutex);
            wake.wait(lock,[this]{return stopping||!pending.empty();});
            if(pending.empty())return;
            auto work=std::move(pending.front());
            pending.pop();
            lock.unlock();
            work();
        }
    }
    void shutdown(){
        {std::lock_guard<std::mutex> lock(mutex);stopping=true;}
        wake.notify_all();
        for(auto& t:workers)t.join();
    }
public:
    WorkerPool(){
        try{for(int i=0;i<8;++i)workers.emplace_back([this]{worker();});}
        catch(...){shutdown();throw;}
    }
    ~WorkerPool(){shutdown();}
    template<class F> void split(int count,F fn){
        std::vector<std::future<void>> done;
        done.reserve(count);
        try{
            for(int i=0;i<count;i++){
                std::packaged_task<void()> task([fn,i]{fn(i);});
                auto future=task.get_future();
                {std::lock_guard<std::mutex> lock(mutex);pending.push(std::move(task));}
                done.push_back(std::move(future));
                wake.notify_one();
            }
            for(auto& f:done)f.get();
        }catch(...){
            for(auto& f:done)if(f.valid())f.wait();
            throw;
        }
    }
};

class SpectralEngine {
    WorkerPool pool;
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
                if(test)pool.split(threads,part);else part(0);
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
