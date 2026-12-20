#pragma once
#include "math_analysis.hpp"
#include "../core/runtime.hpp"
#include <sstream>
#include <fstream>
namespace remote {
class FarmStudy {
    struct Field{
        std::array<std::vector<double>,8> weeks;
        std::vector<double> yields;
        std::string crop,group;
    };
    static double median(std::vector<double>& v){
        std::sort(v.begin(),v.end());
        return (v[v.size()/2]+v[(v.size()-1)/2])/2;
    }
    static std::vector<std::string> columns(std::string line){
        if(!line.empty()&&line.back()=='\r')line.pop_back();
        std::istringstream in(line);
        std::string value;
        std::vector<std::string> result;
        while(std::getline(in,value,','))result.push_back(value);
        return result;
    }
    static double number(const std::string& value){
        size_t end=0;
        double x=std::stod(value,&end);
        if(end!=value.size()||!std::isfinite(x))throw std::invalid_argument("数值无效");
        return x;
    }
    static Json sample(){
        std::map<std::pair<std::string,int>,Field> fields;
        std::map<std::string,std::set<std::string>> groups;
        for(std::string type:{"Spring","Winter"}){
            auto file=type+"_wheat_data.csv";
            auto path=app::root/"samples"/file;
            if(!app::portable&&!std::filesystem::exists(path))path=app::root/"datasets"/file;
            std::ifstream input(path);
            if(!input)throw std::runtime_error("缺少 AGIcam 样例文件");
            std::string line;
            while(std::getline(input,line)){
                auto c=columns(line);
                if(c.size()!=22||c[7]!="NDVI"||c[9].empty()||c[21].empty())continue;
                int month,day,year;
                if(sscanf_s(c[0].c_str(),"%d/%d/%d",&month,&day,&year)!=3||year!=22||(month!=6&&month!=7))continue;
                int offset=day-5+(month==7?30:0);
                if(offset<0||offset>=56)continue;
                auto key=type+c[4];
                auto& field=fields[{key,std::stoi(c[5])}];
                field.crop=type=="Spring"?"春小麦":"冬小麦";field.group=key;
                field.weeks[offset/7].push_back(number(c[9]));
                field.yields.push_back(number(c[21]));
            }
        }
        Json plots=Json::array();
        for(auto& [key,f]:fields){
            Json row=Json::array();int n=0;
            for(auto& week:f.weeks)if(week.empty())row.push_back(nullptr);else{row.push_back(median(week));n++;}
            if(n<6)continue;
            groups[f.crop].insert(f.group);
            plots.push_back({{"id","田块 "+std::to_string(plots.size()+1)},{"label",f.crop},{"group",f.group},
                {"x",MathematicalAnalysis::weekly(Json::array({row})).at(0)},{"yield",median(f.yields)}});
        }
        std::set<std::string> held;
        for(auto& [crop,group]:groups){
            int i=0;for(auto& v:group)if(i++%4==0)held.insert(v);
        }
        for(auto& p:plots)p["test"]=held.count(p["group"].get<std::string>())>0;
        return plots;
    }
    static Json uploaded(const std::string& csv){
        std::istringstream input(csv);
        std::string line;
        std::getline(input,line);
        if(line.find("plot,crop,yield_kg_ha,week1,week2,week3,week4,week5,week6,week7,week8")>3)
            throw std::invalid_argument("请按照模板填写 11 列 CSV");
        Json plots=Json::array();
        while(std::getline(input,line)){
            if(line.empty()||line=="\r")continue;
            auto c=columns(line);
            if(c.size()!=11||c[0].empty()||c[0].size()>100||c[1].size()>100||plots.size()>=1000)
                throw std::invalid_argument("地块编号、列数或行数无效，最多 1000 行");
            Json row=Json::array();
            for(size_t j=3;j<c.size();j++){
                double v=number(c[j]);
                if(std::abs(v)>1)throw std::invalid_argument("NDVI 必须在 -1 到 1 之间");
                row.push_back(v);
            }
            plots.push_back({{"id",c[0]},{"label",c[1]},{"test",c[1].empty()},
                             {"yield",c[2].empty()?Json(nullptr):Json(number(c[2]))},{"x",row}});
        }
        return plots;
    }
public:
    static Json training(){return sample();}
    static Json run(const std::string& input){
        return predict(input.empty()?sample():uploaded(input),input.empty());
    }
    static Json predict(Json plots,bool reference){
        std::map<std::string,Json> truth;
        for(auto& p:plots)if(p["test"].get<bool>()){
            truth[p.at("id").get<std::string>()]=p;
            p["label"]="";p["yield"]=nullptr;
        }
        auto result=MathematicalAnalysis::fit({{"mode","joint"},{"plots",plots}});
        int correct=0;
        Json pairs=Json::array();
        for(auto& p:result){
            auto& ref=truth.at(p.at("id").get<std::string>());
            p["observed"]=ref.at("yield");p["actual"]=ref.at("label");
            correct+=p["label"]==p["actual"];
            pairs.push_back({p["observed"],p["yield"]});
            std::ostringstream svg;
            svg<<"<svg viewBox='0 0 224 66' role='img' aria-label='NDVI 时序曲线'><path stroke='#d6e1e7' d='M0 33H224'/><polyline fill='none' stroke='#087c78' stroke-width='3' points='";
            int i=0;for(double x:ref.at("x"))svg<<7+i++*210./(ref.at("x").size()-1)<<","<<33-30*x<<" ";
            svg<<"'/></svg>";p["chart"]=svg.str();
        }
        return {{"rows",result},{"count",plots.size()},{"metrics",MathematicalAnalysis::errors(pairs)},
            {"accuracy",reference?Json(double(correct)/result.size()):Json(nullptr)}};
    }
};
}
