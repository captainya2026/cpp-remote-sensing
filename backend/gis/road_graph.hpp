#pragma once
#include <opencv2/imgproc.hpp>
#include <queue>
#include <vector>
#include <array>
#include <cmath>
#include <algorithm>
#include <stdexcept>
#include <numeric>
namespace analysis {
class Components {
    std::vector<int> parent;
public:
    explicit Components(int n):parent(n,-1){}
    int find(int x){
        if(parent[x]<0)return x;
        return parent[x]=find(parent[x]);
    }
    bool join(int a,int b){
        a=find(a);b=find(b);
        if(a==b)return false;
        if(parent[a]>parent[b])std::swap(a,b);
        parent[a]+=parent[b];parent[b]=a;
        return true;
    }
    int size(int i){return -parent[find(i)];}
};

class RoadGraph {
    cv::Mat grid;
    int w,h;
    static constexpr int dx[]={1,-1,0,0,1,1,-1,-1};
    static constexpr int dy[]={0,0,1,-1,1,-1,1,-1};
    template<class F> void adjacent(int i,F visit)const{
        int x=i%w,y=i/w;
        for(int j=0;j<8;j++){
            int u=x+dx[j],v=y+dy[j];
            if(u<0||v<0||u>=w||v>=h||!grid.at<uchar>(v,u))continue;
            if(j>=4&&!grid.at<uchar>(v,x)&&!grid.at<uchar>(y,u))continue;
            visit(v*w+u,j<4?1.:std::sqrt(2.));
        }
    }
    int farthest(int start)const{
        std::queue<int> todo;
        std::vector<bool> seen(w*h);
        todo.push(start);seen[start]=true;
        int i=start;
        while(!todo.empty()){
            i=todo.front();todo.pop();
            adjacent(i,[&](int next,double){
                if(!seen[next]){seen[next]=true;todo.push(next);}
            });
        }
        return i;
    }
public:
    struct Network {int count=0,largest=0,total=0,start=-1,end=-1;};
    struct Route {double cost=-1;int visited=0;std::vector<int> path;};
    explicit RoadGraph(const cv::Mat& mask):grid(mask>0),w(mask.cols),h(mask.rows){
        if(mask.empty()||mask.type()!=CV_8UC1||mask.total()>4000000)throw std::invalid_argument("无效路网");
    }
    Network inspect()const{
        Components sets(w*h);
        Network network;
        for(int i=0;i<w*h;i++)if(grid.data[i]){
            ++network.count;++network.total;
            adjacent(i,[&](int next,double){if(next<i&&sets.join(i,next))--network.count;});
            int n=sets.size(i);
            if(n>network.largest){network.largest=n;network.start=i;}
        }
        if(network.start>=0){
            network.start=farthest(network.start);
            network.end=farthest(network.start);
        }
        return network;
    }
    // Morphological skeleton for display. Search uses the original foreground grid.
    cv::Mat skeleton()const{
        cv::Mat a=grid.clone(),out=cv::Mat::zeros(grid.size(),CV_8U),small,opened;
        auto kernel=cv::getStructuringElement(cv::MORPH_CROSS,{3,3});
        while(cv::countNonZero(a)){
            cv::erode(a,small,kernel,{-1,-1},1,cv::BORDER_CONSTANT,cv::Scalar(0));
            cv::dilate(small,opened,kernel);
            out.setTo(255,a>opened);
            std::swap(a,small);
        }
        return out;
    }
    Route search(int start,int end,bool astar)const{
        Route r;
        if(start<0||end<0||start>=w*h||end>=w*h||!grid.data[start]||!grid.data[end])return r;
        using Entry=std::pair<double,int>;
        std::priority_queue<Entry,std::vector<Entry>,std::greater<Entry>> queue;
        std::vector<double> dist(w*h,INFINITY);
        std::vector<int> parent(w*h,-1);
        auto heuristic=[&](int i){return astar?std::hypot(i%w-end%w,i/w-end/w):0.;};
        dist[start]=0;queue.emplace(heuristic(start),start);
        while(!queue.empty()){
            auto [priority,i]=queue.top();queue.pop();
            if(priority>dist[i]+heuristic(i))continue;
            ++r.visited;
            if(i==end){
                r.cost=dist[i];
                for(int p=i;p!=-1;p=parent[p])r.path.push_back(p);
                std::reverse(r.path.begin(),r.path.end());
                break;
            }
            adjacent(i,[&](int next,double step){
                double candidate=dist[i]+step;
                if(candidate<dist[next]){
                    dist[next]=candidate;parent[next]=i;
                    queue.emplace(candidate+heuristic(next),next);
                }
            });
        }
        return r;
    }
};
}
