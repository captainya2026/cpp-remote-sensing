#pragma once
#include <algorithm>
#include <chrono>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <json.hpp>
namespace analysis {
// Bounded rolling latency sample; cumulative counts last until restart.
class Performance {
    struct Stat {
        unsigned long long count=0,failed=0;
        double total=0;
        std::vector<double> recent;
    };
    mutable std::mutex mutex;
    std::map<std::string,Stat> groups;
public:
    void record(const std::string& name,double milliseconds,bool ok){
        std::lock_guard<std::mutex> guard(mutex);
        auto& s=groups[name];
        if(s.recent.size()<100)s.recent.push_back(milliseconds);
        else s.recent[s.count%100]=milliseconds;
        ++s.count;
        s.failed+=!ok;
        s.total+=milliseconds;
    }
    nlohmann::json snapshot()const{
        nlohmann::json rows=nlohmann::json::array();
        std::lock_guard<std::mutex> guard(mutex);
        for(auto& [name,s]:groups){
            auto sorted=s.recent;
            std::sort(sorted.begin(),sorted.end());
            rows.push_back({{"kind",name},{"count",s.count},{"failed",s.failed},
                {"meanMs",s.total/s.count},{"p95Ms",sorted[(95*sorted.size()-1)/100]}});
        }
        return rows;
    }
};
inline Performance& performance(){
    static Performance stats;
    return stats;
}
class Timer {
    using Clock=std::chrono::steady_clock;
    Clock::time_point start=Clock::now();
public:
    double elapsed()const{
        return std::chrono::duration<double,std::milli>(Clock::now()-start).count();
    }
};
}
