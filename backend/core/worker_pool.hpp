#include <memory>
#include <iostream>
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
    int active=0;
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
            ++active;
            lock.unlock();
            work();
            lock.lock();
            --active;
        }
    }
    void shutdown(){
        {std::lock_guard<std::mutex> lock(mutex);stopping=true;}
        wake.notify_all();
        for(auto& t:workers)t.join();
    }
public:
    struct Load {size_t threads,queued;int active;};
    Load load(){
        std::lock_guard<std::mutex> lock(mutex);
        return {workers.size(),pending.size(),active};
    }
    WorkerPool(){
        try{for(int i=0;i<8;++i)workers.emplace_back([this]{worker();});}
        catch(...){shutdown();throw;}
    }
    ~WorkerPool(){shutdown();}
    template<class F> void post(F fn){
        std::packaged_task<void()> task(std::move(fn));
        {
            std::lock_guard<std::mutex> guard(mutex);
            if(stopping)throw std::runtime_error("pool stopped");
            pending.push(std::move(task));
        }
        wake.notify_one();
    }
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

inline WorkerPool& pool(){static WorkerPool instance;return instance;}

// One finite drain per source. Submissions while draining set dirty, so no wakeup is lost.
class JobSource : public std::enable_shared_from_this<JobSource> {
    std::mutex gate;
    bool active=false,dirty=false;
    virtual bool processOne()=0;
    void drain(){
        for(;;){
            try{
                if(processOne())continue;
            }catch(const std::exception& e){std::cerr<<"queue: "<<e.what()<<std::endl;}
            std::lock_guard<std::mutex> guard(gate);
            if(!dirty){active=false;return;}
            dirty=false;
        }
    }
public:
    virtual ~JobSource()=default;
    void kick(){
        std::lock_guard<std::mutex> guard(gate);
        if(active){dirty=true;return;}
        auto self=shared_from_this();
        pool().post([self]{self->drain();});
        active=true;
    }
};
inline std::weak_ptr<JobSource> buildings;
}
