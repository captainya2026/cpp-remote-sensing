#include "../core/runtime.hpp"
#include <fstream>
#include <opencv2/imgproc.hpp>
#include "image_engine.hpp"
#include <opencv2/dnn.hpp>
#include <opencv2/imgcodecs.hpp>
#include <mutex>
#include <filesystem>
#include <array>
#define NOMINMAX
#include <windows.h>
#include <onnxruntime_c_api.h>

namespace remote {
namespace {
class InferenceSession {
public:
    virtual ~InferenceSession()=default;
    virtual cv::Mat run(const cv::Mat& tensor)=0;
};
class RoadSession final : public InferenceSession {
    const OrtApi* api=nullptr;
    OrtEnv* env=nullptr;
    OrtSession* session=nullptr;
    OrtMemoryInfo* memory=nullptr;
    void check(OrtStatus* status){
        if(!status)return;
        std::string msg=api->GetErrorMessage(status);
        api->ReleaseStatus(status);
        throw std::runtime_error(msg);
    }
    void release(){
        if(session)api->ReleaseSession(session);
        if(memory)api->ReleaseMemoryInfo(memory);
        if(env)api->ReleaseEnv(env);
    }
public:
    RoadSession(){
        auto dll=app::runtime()/"onnxruntime/capi/onnxruntime.dll";
        static HMODULE lib=LoadLibraryExW(dll.c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
        auto get=lib?reinterpret_cast<decltype(&OrtGetApiBase)>(GetProcAddress(lib,"OrtGetApiBase")):nullptr;
        if(!get||!(api=get()->GetApi(ORT_API_VERSION)))throw std::runtime_error("缺少 ONNX Runtime 1.19+");
        OrtSessionOptions* opts=nullptr;
        try{
            check(api->CreateEnv(ORT_LOGGING_LEVEL_WARNING,"roads",&env));
            check(api->CreateSessionOptions(&opts));
            check(api->SetIntraOpNumThreads(opts,4));
            check(api->CreateCpuMemoryInfo(OrtArenaAllocator,OrtMemTypeDefault,&memory));
            auto model=app::model("deepness-roads.onnx");
            check(api->CreateSession(env,model.c_str(),opts,&session));
            api->ReleaseSessionOptions(opts);
        }catch(...){if(opts)api->ReleaseSessionOptions(opts);release();throw;}
    }
    ~RoadSession(){release();}
    cv::Mat run(const cv::Mat& input) override{
        if(input.type()!=CV_32F||!input.isContinuous()||input.total()!=3*512*512)
            throw std::invalid_argument("道路模型输入格式无效");
        const int64_t shape[]={1,3,512,512};
        int dims[]={1,2,512,512};
        cv::Mat scores(4,dims,CV_32F);
        OrtValue *in=nullptr,*out=nullptr;
        const char *x="input",*y="output";
        const int64_t target[]={1,2,512,512};
        try{
            check(api->CreateTensorWithDataAsOrtValue(memory,input.data,input.total()*4,shape,4,ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&in));
            check(api->CreateTensorWithDataAsOrtValue(memory,scores.data,scores.total()*4,target,4,ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT,&out));
            const OrtValue* inputs[]={in};
            check(api->Run(session,nullptr,&x,inputs,1,&y,1,&out));
        }catch(...){if(in)api->ReleaseValue(in);if(out)api->ReleaseValue(out);throw;}
        api->ReleaseValue(in);api->ReleaseValue(out);
        return scores;
    }
};
class OpenCvSession final : public InferenceSession {
    std::mutex lock;
    cv::dnn::Net net;
    const char* filename;
public:
    explicit OpenCvSession(const char* path):filename(path){}
    cv::Mat run(const cv::Mat& tensor) override{
        std::lock_guard<std::mutex> guard(lock);
        if(net.empty()){
            std::ifstream in(app::model(filename),std::ios::binary|std::ios::ate);
            if(!in)throw std::runtime_error("模型文件缺失");
            std::vector<uchar> bytes(static_cast<size_t>(in.tellg()));
            in.seekg(0);
            if(!in.read(reinterpret_cast<char*>(bytes.data()),bytes.size()))throw std::runtime_error("模型读取失败");
            net=cv::dnn::readNetFromONNX(bytes);
        }
        net.setInput(tensor);
        return net.forward().clone();
    }
};
InferenceSession& session(Model model){
    switch(model){
        case Model::Road:{static RoadSession roads;return roads;}
        case Model::Building:{static OpenCvSession buildings("panoptes-buildings-v1.onnx");return buildings;}
        case Model::LandCover:{static OpenCvSession land("flair_12cl_resnet34_unet.onnx");return land;}
        case Model::Scene:{static OpenCvSession scene("eurosat-resnet50-opencv.onnx");return scene;}
    }
    throw std::invalid_argument("未知推理类型");
}
}
cv::Mat ImageEngine::forward(Model model,const cv::Mat& tensor){
    return session(model).run(tensor);
}
cv::Mat ImageEngine::clean(cv::Mat mask,int radius,int minimum,int* count){
    if(radius>0){
        auto kernel=cv::getStructuringElement(cv::MORPH_CROSS,{3,3});
        cv::morphologyEx(mask,mask,cv::MORPH_CLOSE,kernel,{-1,-1},radius,cv::BORDER_CONSTANT,cv::Scalar(0));
    }
    cv::Mat labels,stats,centers;
    const int components=cv::connectedComponentsWithStats(mask,labels,stats,centers,8);
    if(count){
        *count=0;
        for(int i=1;i<components;i++)if(stats.at<int>(i,cv::CC_STAT_AREA)>=minimum)++*count;
    }
    for(int i=0;i<mask.rows;i++){
        auto p=mask.ptr<uchar>(i);
        auto row=labels.ptr<int>(i);
        for(int j=0;j<mask.cols;j++)if(p[j]&&stats.at<int>(row[j],cv::CC_STAT_AREA)<minimum)p[j]=0;
    }
    return mask;
}
cv::Mat ImageEngine::decode(const std::string& bytes){
    auto img=cv::imdecode(std::vector<uchar>(bytes.begin(),bytes.end()),cv::IMREAD_COLOR);
    if(img.empty()||img.total()>16000000)throw std::invalid_argument("无法读取影像或影像过大");
    return img;
}
std::string ImageEngine::png(const cv::Mat& img){
    std::vector<uchar> bytes;
    if(!cv::imencode(".png",img,bytes))throw std::runtime_error("编码失败");
    return {bytes.begin(),bytes.end()};
}
cv::Mat ImageEngine::segment(Model model,const cv::Mat& bgr){
    bool land=model==Model::LandCover;
    bool single=model!=Model::Road && bgr.size()==cv::Size(512,512);
    cv::Mat padded,mask(bgr.size(),CV_8U);
    if(single)padded=bgr;
    else cv::copyMakeBorder(bgr,padded,32,512,32,512,cv::BORDER_REPLICATE);
    int step=single?512:448,offset=single?0:32;
    for(int y=0;y<bgr.rows;y+=step)for(int x=0;x<bgr.cols;x+=step){
        auto tile=padded(cv::Rect(x,y,512,512));
        auto input=cv::dnn::blobFromImage(tile,land?1.:1./255,tile.size(),
            land?cv::Scalar(105.08,110.87,101.82):cv::Scalar(),true);
        if(land){
            const float stddev[]={52.17f,45.38f,44.f};
            for(int c=0;c<3;c++){
                cv::Mat plane(tile.size(),CV_32F,input.ptr<float>(0,c));
                plane/=stddev[c];
            }
        }
        auto scores=forward(model,input);
        int channels=land?12:2;
        if(scores.dims!=4||scores.size[1]<channels||scores.size[2]!=512||scores.size[3]!=512||scores.type()!=CV_32F)
            throw std::runtime_error("模型输出尺寸异常");
        cv::Mat classes=cv::Mat::zeros(tile.size(),CV_8U);
        cv::Mat best(tile.size(),CV_32F,scores.ptr<float>(0,0));
        for(int c=1;c<channels;c++){
            cv::Mat plane(tile.size(),CV_32F,scores.ptr<float>(0,c));
            cv::Mat higher=plane>best;
            classes.setTo(land?c:255,higher);
            plane.copyTo(best,higher);
        }
        cv::Rect dest(x,y,std::min(step,bgr.cols-x),std::min(step,bgr.rows-y));
        classes(cv::Rect(offset,offset,dest.width,dest.height)).copyTo(mask(dest));
    }
    return mask;
}
}
