#pragma once
#include "../gis/geodata.hpp"
#include "math_analysis.hpp"
#include <sstream>
#include <set>
#include <map>

namespace remote {
class Season {
    static std::string date(const std::string& filename){
        auto s=filename.substr(0,10);
        if(s.size()!=10||s[4]!='-'||s[7]!='-'||s.find_first_not_of("0123456789-")!=std::string::npos||
           std::count(s.begin(),s.end(),'-')!=2)
            throw std::invalid_argument("文件名请以 YYYY-MM-DD 开头");
        int y=std::stoi(s.substr(0,4)),m=std::stoi(s.substr(5,2)),d=std::stoi(s.substr(8));
        int days[]={0,31,28,31,30,31,30,31,31,30,31,30,31};
        if(y%4==0&&(y%100!=0||y%400==0))days[2]++;
        if(!y||m<1||m>12||d<1||d>days[m])throw std::invalid_argument("采集日期无效");
        return s;
    }
    static std::vector<std::string> fields(std::string s){
        if(!s.empty()&&s.back()=='\r')s.pop_back();
        std::vector<std::string> out;
        std::string v;
        bool quoted=false;
        for(size_t i=0;i<s.size();++i){
            if(s[i]=='"'){
                if(quoted&&i+1<s.size()&&s[i+1]=='"'){v+='"';++i;}
                else quoted=!quoted;
            }else if(s[i]==','&&!quoted){out.push_back(v);v.clear();}
            else v+=s[i];
        }
        if(quoted)throw std::invalid_argument("CSV 引号不匹配");
        out.push_back(v);
        return out;
    }
public:
    static Json boundaries(const Json& collection){
        Json plots=Json::object();
        for(auto& f:collection.at("features")){
            auto& key=f.at("properties").at("plot");
            std::string id=key.is_string()?key.get<std::string>():key.dump();
            auto& g=f.at("geometry");
            if((!key.is_string()&&!key.is_number_integer())||id.empty()||plots.contains(id)||
                (g.at("type")!="Polygon"&&g.at("type")!="MultiPolygon"))
                throw std::invalid_argument("地块编号为空、重复或边界类型错误");
            plots[id]=g;
        }
        if(plots.empty()||plots.size()>1000)throw std::invalid_argument("请提供 1 至 1000 个地块");
        return plots;
    }
    static Json extract(GeoRaster& raster,const Json& plots,int red,int nir){
        if(!raster.referenced||!plots.is_object()||plots.empty()||plots.size()>5000)
            throw std::invalid_argument("缺少坐标信息或地块数量无效");
        Json result;
        for(auto& [key,geometry]:plots.items()){
            double value=raster.medianIndex(geometry.dump(),red,nir);
            if(!std::isfinite(value))throw std::invalid_argument("地块 "+key+" 缺少有效观测");
            result[key]=value;
        }
        return result;
    }
    static Json assemble(const Json& request){
        std::map<std::string,Json> series;
        for(auto& obs:request.at("observations")){
            auto day=date(obs.at("name"));
            if(!series.emplace(day,obs.at("values")).second)throw std::invalid_argument("重复观测日期 "+day);
        }
        if(series.size()<3||series.size()>512)throw std::invalid_argument("需要 3 至 512 个不同观测日期");
        auto csv=request.at("labels").get<std::string>();
        if(csv.compare(0,3,"\xef\xbb\xbf")==0)csv.erase(0,3);
        std::istringstream input(csv);
        std::string line;
        std::getline(input,line);
        auto header=fields(line);
        auto index=[&](std::string name){return std::find(header.begin(),header.end(),name)-header.begin();};
        size_t id=index("plot"),crop=index("crop"),yield=index("yield_kg_ha");
        if(id>=header.size()||crop>=header.size())throw std::invalid_argument("缺少 plot 或 crop 列");
        Json rows=Json::array(),dates=Json::array();
        for(auto& [day,values]:series)dates.push_back(day);
        std::set<std::string> seen;
        while(std::getline(input,line)){
            if(line.empty()||line=="\r")continue;
            auto c=fields(line);
            if(c.size()!=header.size()||c[id].empty()||!seen.insert(c[id]).second)
                throw std::invalid_argument("调查表列数错误或地块编号重复");
            Json y=nullptr;
            if(yield<c.size()&&!c[yield].empty()){
                size_t end=0;
                double value=std::stod(c[yield],&end);
                if(end!=c[yield].size()||!std::isfinite(value)||value<0)throw std::invalid_argument("实测单产无效");
                y=value;
            }
            Json x=Json::array();
            for(auto& [day,values]:series){
                if(!values.contains(c[id])||!values.at(c[id]).is_number())throw std::invalid_argument("地块与影像不匹配 "+c[id]);
                x.push_back(values.at(c[id]));
            }
            rows.push_back({{"id",c[id]},{"label",c[crop]},{"yield",y},{"test",c[crop].empty()},{"x",x}});
        }
        for(auto& [day,values]:series)if(rows.empty()||rows.size()!=values.size())
            throw std::invalid_argument("地块与调查表数量不同");
        return {{"dates",dates},{"plots",rows}};
    }
};
}
