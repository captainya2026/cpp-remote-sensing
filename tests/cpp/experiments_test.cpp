#include "../../backend/gis/spectral_engine.hpp"
#include "../../backend/gis/road_graph.hpp"
#include <iostream>
using namespace analysis;
void require(bool ok,const char* message){
    if(!ok)throw std::runtime_error(message);
}
int main(){
    using Engine=SpectralEngine;
    Engine engine;
    Engine::Pixel sample{.2f,.4f,.1f,.6f};
    std::vector<Engine::Pixel> pixels(1031,sample);
    double expected[]={.5,.5,-.2,.2,.6/1.3};
    for(int i=0;i<5;i++){
        auto result=engine.run(static_cast<Engine::Index>(i),pixels);
        require(result.identical,"parallel consistency");
        require(std::abs(result.values.back()-expected[i])<1e-5,"index or tail");
    }
    require(std::isnan(Engine::evaluate(Engine::NDVI,{0,1,1,0})),"zero denominator");
    require(std::isnan(Engine::evaluate(Engine::SAVI,{NAN,1,1,1})),"missing band");
    cv::Mat a=cv::Mat::zeros(9,9,CV_8U);
    cv::rectangle(a,{1,1},{7,7},cv::Scalar(255),1);
    RoadGraph graph(a);
    auto metrics=graph.inspect();
    require(metrics.count==1 && metrics.largest==24,"component size");
    auto line=graph.search(10,16,true);
    require(line.cost==6 && line.path.size()==7,"straight route");
    a.at<uchar>(1,4)=0;
    RoadGraph detour(a);
    auto astar=detour.search(10,16,true);
    auto dijkstra=detour.search(10,16,false);
    require(astar.cost>line.cost && std::abs(astar.cost-dijkstra.cost)<1e-6,"detour");
    a.at<uchar>(7,4)=0;
    RoadGraph split(a);
    require(split.inspect().count==2 && split.search(10,16,false).cost<0,"unreachable");
    require(split.search(-1,10,true).cost<0,"invalid start");
    require(split.search(10,10,true).cost==0,"same point");
    require(cv::countNonZero(graph.skeleton())>0,"skeleton");
    cv::Mat b=cv::Mat::eye(2,2,CV_8U);
    require(RoadGraph(b).inspect().count==2,"corner cutting");
    std::cout<<"Spectral and route checks passed\n";
}
