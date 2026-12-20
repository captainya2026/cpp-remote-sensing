#include "analysis_strategy.hpp"
#include "../database/repositories.hpp"
#include "../algorithms/math_analysis.hpp"
#include "mask_analysis.hpp"
#include <opencv2/imgproc.hpp>
namespace remote {
namespace {
using namespace std;
class BuildingStrategy final:public AnalysisStrategy {
public:
    static cv::Mat mask(const cv::Mat& pixels,int minimum,int* count){
        return ImageEngine::clean(ImageEngine::segment(Model::Building,pixels),0,minimum,count);
    }
    AnalysisOutput run(const AnalysisInput& in)const override{
        if(in.pixels.empty())throw invalid_argument("缺少建筑提取输入");
        return {{},{},mask(in.pixels,in.minimum,in.regions)};
    }
};
class StoredStrategy:public AnalysisStrategy {
    virtual AnalysisOutput analyze(Database&,const Json&)const=0;
    size_t count;
protected:
    explicit StoredStrategy(size_t n=1):count(n){}
public:
    AnalysisOutput run(const AnalysisInput& input)const final{
        if(!input.db||!input.args.is_array()||input.args.size()!=count)
            throw invalid_argument("请检查任务输入数量");
        for(const auto& id:input.args)
            if(!id.is_number_integer()||id.get<Id>()<=0)throw invalid_argument("无效记录编号");
        return analyze(*input.db,input.args);
    }
};
class RoadStrategy final:public StoredStrategy {
    AnalysisOutput analyze(Database& db,const Json& args)const override{
        auto image=ImageRepository::get(db,args.at(0));
        auto mask=image.segment(Model::Road);
        return {{{"候选道路像素",cv::countNonZero(mask)},{"模型","Deepness Roads · C++ ONNX Runtime"}},ImageEngine::png(mask)};
    }
};
class CroplandStrategy final:public StoredStrategy {
    AnalysisOutput analyze(Database& db,const Json& args)const override{
        auto img=ImageRepository::get(db,args.at(0));
        auto classes=img.segment(Model::LandCover);
        cv::Mat mask=(classes==10)|(classes==11);
        Json info={{"模型","FLAIR-INC 10+11"},{"核验方式","缺少坐标或非 2021 年，仅使用模型候选"}};
        if(app::portable)info["核验方式"]="离线模型候选，未联网核验 WorldCover";
        int valid=mask.rows*mask.cols;
        try{
            const auto& geo=img.raster();
            if(geo.size==mask.size()){
                auto zone=geo.valid();
                valid=cv::countNonZero(zone);
                mask.setTo(0,zone==0);
                int raw=cv::countNonZero(mask);
                info["原始候选像素"]=raw;
                if(raw==0||raw==valid)info["复核提示"]="模型判为单一类别，请核对原始影像与实地标签。";
                if(!app::portable&&geo.referenced&&img.date().rfind("2021-",0)==0){
                    auto ref=geo.worldcover();
                    cv::Mat common=(ref>0)&zone;
                    int n=cv::countNonZero(common);
                    if(n){
                        cv::Mat crop=(ref==40)&common;
                        double fraction=double(cv::countNonZero((mask!=crop)&common))/n;
                        info["参考耕地像素"]=cv::countNonZero(crop);
                        info["公共有效像素"]=n;
                        info["分歧比例"]=to_string(100*fraction)+"%";
                        info["核验方式"]="双源一致区 · © ESA WorldCover 2021 v200 / Copernicus Sentinel · CC BY 4.0";
                        if(fraction>.35)info["复核提示"]="模型与参考图分歧超过 35%，请复核。";
                        mask&=crop;
                    }else info["核验方式"]="参考图无有效覆盖，仅使用模型候选";
                }
                if(isfinite(geo.pixelArea()))info["投影面积 m²"]=geo.pixelArea()*cv::countNonZero(mask);
            }
        }catch(const exception&){info["核验方式"]="空间参考不可用，仅使用模型候选";}
        if(!valid)throw runtime_error("没有有效像素");
        info["候选耕地像素"]=cv::countNonZero(mask);
        if(!cv::countNonZero(mask))info["复核提示"]="候选为空，请核对原图与实地标签。";
        return {info,ImageEngine::png(mask)};
    }
};
class ChangeStrategy final:public StoredStrategy {
public:
    ChangeStrategy():StoredStrategy(2){}
    AnalysisOutput analyze(Database& db,const Json& args)const override{
        Id first=args.at(0),second=args.at(1);
        auto a=ImageRepository::get(db,first),b=ImageRepository::get(db,second);
        if(a.date().empty()||a.date()>=b.date())throw invalid_argument("请按采集日期选择前后期");
        const auto& x=a.raster(); const auto& y=b.raster();
        cv::Mat zone=x.valid()&x.align(y,y.valid());
        if(!cv::countNonZero(zone))throw invalid_argument("无公共有效区");
        auto left=BuildingStrategy::mask(a.pixels(),8,nullptr);
        auto right=x.align(y,BuildingStrategy::mask(b.pixels(),8,nullptr));
        if(left.size()!=zone.size())throw invalid_argument("前期影像和网格不匹配");
        auto stats=compare_masks(left&zone,right&zone);
        cv::Vec3b colors[]={{238,235,230},{43,113,235},{209,125,38},{84,133,55}};
        cv::Mat out=cv::Mat::zeros(zone.size(),CV_8UC3);
        for(int i=0;i<zone.rows;i++)for(int j=0;j<zone.cols;j++)
            if(zone.at<uchar>(i,j))out.at<cv::Vec3b>(i,j)=colors[stats.classes.at<uchar>(i,j)];
        return {{{"橙色新增",stats.counts[1]},{"蓝色减少",stats.counts[2]},{"绿色共有",stats.counts[3]},
                 {"公共有效像素",cv::countNonZero(zone)}},ImageEngine::png(out)};
    }
};
template<bool EstimateYield>
class FarmStrategy final:public StoredStrategy {
    AnalysisOutput analyze(Database& db,const Json& args)const override{
        Id id=args.at(0);
        string kind=EstimateYield?"作物估产":"作物分类";
        auto rows=SampleRepository::byKind(db,kind);
        auto& t=rows.at(id);
        bool yield=kind=="作物估产";
        Json data={{"mode",yield?"yield":"class"}};
        Json training=Json::array();
        for(auto& [i,row]:rows){
            if(i!=id){
                if(row["plot"]==t["plot"]||row["season"]!=t["season"]||row["bands"]!=t["bands"]||
                  row["label"].is_null()||row["label"]==""||(yield&&row["crop"]!=t["crop"]))continue;
                training.push_back(i);
            }
            data["plots"].push_back({{"x",row["series"]},{"id",to_string(i)},{"test",i==id},
                   {"label",row["crop"]},{"yield",yield&&i!=id?row["label"]:Json(nullptr)}});
        }
        Json p=MathematicalAnalysis::fit(data).at(0);
        Json result={{"地块",t["plot"]},{"年份",t["year"]},{"季次",t["season"]},{"训练样本",training},
                     {"作物",p["label"]},{"版本","cpp-ndvi-v2"},{"模型",yield?"均值与峰值线性回归":"最近质心"}};
        if(yield){
            if(!p["yield"].is_number()||!isfinite(p["yield"].get<double>()))throw invalid_argument("同类有效训练样本不足、特征线性相关或预测为负");
            result["单产"]=p["yield"];result["系数"]=p["coefficients"];result["单位"]="kg/ha";
        }
        return {result,{}};
    }
};
}
const AnalysisStrategy& AnalysisStrategy::forCase(const std::string& kind){
    static const BuildingStrategy buildings;
    static const CroplandStrategy cropland;
    static const RoadStrategy roads;
    static const ChangeStrategy change;
    static const FarmStrategy<false> classify;
    static const FarmStrategy<true> estimate;
    static const std::map<std::string,const AnalysisStrategy*> cases{
        {"建筑物提取",&buildings},{"道路提取",&roads},{"耕地提取",&cropland},
        {"变化监测",&change},{"作物分类",&classify},{"作物估产",&estimate}};
    auto found=cases.find(kind);
    if(found==cases.end())throw std::invalid_argument("不支持的任务");
    return *found->second;
}
}
