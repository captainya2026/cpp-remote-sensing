#include "../gis/spectral_engine.hpp"
#include "../gis/road_graph.hpp"
#include <httplib.h>
#include <opencv2/imgcodecs.hpp>
#include <sstream>
#include <mutex>
#include <chrono>

namespace {
using namespace analysis;
using Request=httplib::Request;
using Response=httplib::Response;
int param(const Request& r,const std::string& name,int low,int high){
    auto s=r.get_param_value(name);
    size_t length=0;
    int value=std::stoi(s,&length);
    if(length!=s.size()||value<low||value>high)throw std::invalid_argument("参数越界");
    return value;
}
class ExperimentService {
    SpectralEngine engine;
    std::mutex gate;
    void spectral(const Request& req,Response& res){
        using Pixel=SpectralEngine::Pixel;
        static_assert(sizeof(Pixel)==16);
        auto index=param(req,"op",0,4);
        if(req.body.empty()||req.body.size()%sizeof(Pixel)||req.body.size()>4000000*sizeof(Pixel))
            throw std::invalid_argument("需要 1 至 400 万个四波段像素");
        std::vector<Pixel> pixels(req.body.size()/sizeof(Pixel));
        std::memcpy(pixels.data(),req.body.data(),req.body.size());
        auto result=engine.run(static_cast<SpectralEngine::Index>(index),pixels);
        std::ostringstream timing;
        for(int j=0;j<4;j++)timing<<(j?",":"")<<result.ms[j];
        res.set_header("X-Milliseconds",timing.str());
        res.set_header("X-Identical",result.identical?"1":"0");
        res.set_content(reinterpret_cast<const char*>(result.values.data()),
            result.values.size()*sizeof(float),"application/octet-stream");
    }
    void road(const Request& req,Response& res){
        if(req.body.empty()||req.body.size()>8000000)throw std::invalid_argument("道路掩膜大小无效");
        auto raw=cv::imdecode(std::vector<uchar>(req.body.begin(),req.body.end()),cv::IMREAD_GRAYSCALE);
        RoadGraph original(raw);
        auto net=original.inspect();
        if(net.largest<2)throw std::invalid_argument("无可连接的道路像素");
        int w=raw.cols,h=raw.rows;
        auto point=[&](std::string name){
            int x=param(req,name+"x",0,w-1),y=param(req,name+"y",0,h-1);
            return y*w+x;
        };
        if(req.has_param("sx")){net.start=point("s");net.end=point("e");}
        auto baseline=original.search(net.start,net.end,true);
        auto mask=raw.clone();
        if(req.has_param("bx")){
            int i=point("b");
            cv::circle(mask,{i%w,i/w},param(req,"r",1,500),cv::Scalar(0),-1);
        }
        if(req.has_param("blocks")){
            std::istringstream coords(req.get_param_value("blocks"));
            int x,y;
            while(coords>>x){
                if(!(coords>>y)||x<0||x>=w||y<0||y>=h)throw std::invalid_argument("无效阻断位置");
                cv::circle(mask,{x,y},param(req,"radius",0,100),cv::Scalar(0),-1);
            }
            if(!coords.eof())throw std::invalid_argument("无效阻断位置");
        }
        RoadGraph graph(mask);
        auto t1=std::chrono::steady_clock::now();
        auto a=graph.search(net.start,net.end,true);
        auto t2=std::chrono::steady_clock::now();
        auto d=graph.search(net.start,net.end,false);
        auto t3=std::chrono::steady_clock::now();
        if(std::abs(a.cost-d.cost)>1e-6)throw std::runtime_error("两种算法路径长度不一致");
        auto ms=[](auto dt){return std::chrono::duration<double,std::milli>(dt).count();};
        std::ostringstream header;
        header.precision(12);
        header<<net.count<<','<<net.total<<','<<net.largest<<','<<net.start<<','<<net.end<<','
              <<baseline.cost<<','<<a.cost<<','<<a.visited<<','<<d.visited<<','<<ms(t2-t1)<<','<<ms(t3-t2);
        res.set_header("X-Network",header.str());
        cv::Mat out=cv::Mat::zeros(raw.size(),CV_8U);
        out.setTo(1,mask);
        out.setTo(2,graph.skeleton());
        out.setTo(3,raw!=mask);
        for(int i:baseline.path)if(out.data[i]!=3)out.data[i]=4;
        for(int i:a.path)out.data[i]=5;
        if(req.has_param("color")){
            const cv::Vec3b palette[]={{50,39,22},{130,114,94},{199,173,135},{68,78,244},{29,192,251},{169,231,35}};
            cv::Mat rgb(out.size(),CV_8UC3);
            for(size_t i=0;i<out.total();++i)rgb.ptr<cv::Vec3b>()[i]=palette[out.data[i]];
            out=rgb;
        }
        std::vector<uchar> bytes;
        cv::imencode(".png",out,bytes);
        res.set_content(reinterpret_cast<const char*>(bytes.data()),bytes.size(),"image/png");
    }
public:
    void handle(const Request& req,Response& res){
        std::lock_guard<std::mutex> guard(gate);
        try{
            if(req.path=="/api/lab/spectral")spectral(req,res);
            else road(req,res);
        }catch(const std::exception&){
            res.status=400;
            res.set_content(req.path=="/api/lab/road"?"请检查路网、起终点与阻断范围，至少需要两个相连道路像素。":"请检查波段、影像大小和算法编号。","text/plain; charset=utf-8");
        }
    }
};
}
void register_experiments(httplib::Server& server){
    auto api=std::make_shared<ExperimentService>();
    server.Post("/api/lab/(spectral|road)",[api](const Request& r,Response& s){api->handle(r,s);});
}
