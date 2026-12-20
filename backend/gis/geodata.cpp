#include "../core/runtime.hpp"
#define NOMINMAX
#include <windows.h>
#include "geodata.hpp"
#include <filesystem>
#include <atomic>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
namespace remote {
namespace {
// Windows x64 GDAL stable C ABI. Resolve the installed Rasterio runtime by path.
using H=void*;
using S=const char*;
struct Gdal {
    HMODULE lib=nullptr;
    template<class T>T symbol(S name){
        auto fn=GetProcAddress(lib,name);
        if(!fn)throw std::runtime_error(std::string("缺少 GDAL 接口 ")+name);
        return reinterpret_cast<T>(fn);
    }
#define GD(ret,name,...) ret (*name)(__VA_ARGS__)=nullptr
    GD(void,GDALAllRegister);
    GD(void,CPLSetConfigOption,S,S);
    GD(H,VSIFileFromMemBuffer,S,unsigned char*,unsigned long long,int);
    GD(int,VSIFCloseL,H);
    GD(int,VSIUnlink,S);
    GD(unsigned char*,VSIGetMemFileBuffer,S,unsigned long long*,int);
    GD(int,GDALGetRasterDataType,H);
    GD(H,GDALOpen,S,int);
    GD(int,GDALClose,H);
    GD(int,GDALGetRasterXSize,H);
    GD(int,GDALGetRasterYSize,H);
    GD(int,GDALGetRasterCount,H);
    GD(H,GDALGetRasterBand,H,int);
    GD(H,GDALGetMaskBand,H);
    GD(S,GDALGetProjectionRef,H);
    GD(int,GDALGetGeoTransform,H,double*);
    GD(int,GDALSetProjection,H,S);
    GD(int,GDALSetGeoTransform,H,double*);
    GD(int,GDALRasterIO,H,int,int,int,int,int,H,int,int,int,int,int);
    GD(H,GDALGetDriverByName,S);
    GD(H,GDALCreate,H,S,int,int,int,int,char**);
    GD(int,GDALReprojectImage,H,S,H,S,int,double,double,H,H,H);
    GD(H,OSRNewSpatialReference,S);
    GD(void,OSRDestroySpatialReference,H);
    GD(int,OSRImportFromEPSG,H,int);
    GD(void,OSRSetAxisMappingStrategy,H,int);
    GD(int,OSRIsProjected,H);
    GD(double,OSRGetLinearUnits,H,char**);
    GD(H,OCTNewCoordinateTransformation,H,H);
    GD(void,OCTDestroyCoordinateTransformation,H);
    GD(int,OCTTransform,H,int,double*,double*,double*);
    GD(H,OGR_G_CreateGeometryFromJson,S);
    GD(int,OGR_G_IsValid,H);
    GD(int,OGR_G_IsEmpty,H);
    GD(void,OGR_G_DestroyGeometry,H);
    GD(int,OGR_G_Transform,H,H);
    GD(int,GDALRasterizeGeometries,H,int,const int*,int,const H*,H,H,const double*,char**,H,H);
#undef GD
    Gdal(){
        namespace fs=std::filesystem;
        for(auto& file:fs::directory_iterator(app::runtime()/"rasterio.libs")){
            auto name=file.path().filename().string();
            if(name.rfind("gdal",0)==0&&file.path().extension()==".dll"){
                lib=LoadLibraryExW(file.path().c_str(),nullptr,LOAD_WITH_ALTERED_SEARCH_PATH);
                if(lib)break;
            }
        }
        if(!lib)throw std::runtime_error("无法载入 GDAL，请安装 Rasterio 环境");
#define LOAD(f) f=symbol<decltype(f)>(#f)
        LOAD(GDALAllRegister);LOAD(CPLSetConfigOption);LOAD(VSIFileFromMemBuffer);
        LOAD(VSIGetMemFileBuffer);LOAD(GDALGetRasterDataType);
        LOAD(VSIFCloseL);LOAD(VSIUnlink);LOAD(GDALOpen);LOAD(GDALClose);
        LOAD(GDALGetRasterXSize);LOAD(GDALGetRasterYSize);LOAD(GDALGetRasterCount);
        LOAD(GDALGetRasterBand);LOAD(GDALGetMaskBand);LOAD(GDALGetProjectionRef);
        LOAD(GDALGetGeoTransform);LOAD(GDALSetProjection);LOAD(GDALSetGeoTransform);
        LOAD(GDALRasterIO);LOAD(GDALGetDriverByName);LOAD(GDALCreate);LOAD(GDALReprojectImage);
        LOAD(OSRNewSpatialReference);LOAD(OSRDestroySpatialReference);LOAD(OSRImportFromEPSG);
        LOAD(OSRSetAxisMappingStrategy);LOAD(OSRIsProjected);LOAD(OSRGetLinearUnits);
        LOAD(OCTNewCoordinateTransformation);LOAD(OCTDestroyCoordinateTransformation);LOAD(OCTTransform);
        LOAD(OGR_G_IsValid);LOAD(OGR_G_IsEmpty);LOAD(OGR_G_CreateGeometryFromJson);LOAD(OGR_G_DestroyGeometry);LOAD(OGR_G_Transform);
        LOAD(GDALRasterizeGeometries);
#undef LOAD
        CPLSetConfigOption("PROJ_DATA",(app::runtime()/"rasterio/proj_data").u8string().c_str());
        CPLSetConfigOption("GDAL_DATA",(app::runtime()/"rasterio/gdal_data").u8string().c_str());
        CPLSetConfigOption("GDAL_DISABLE_READDIR_ON_OPEN","EMPTY_DIR");
        CPLSetConfigOption("GDAL_HTTP_TIMEOUT","12");
        CPLSetConfigOption("GDAL_HTTP_CONNECTTIMEOUT","5");
        CPLSetConfigOption("CURL_CA_BUNDLE",(app::runtime()/"certifi/cacert.pem").u8string().c_str());
        CPLSetConfigOption("GDAL_SKIP","VRT WMS");
        GDALAllRegister();
    }
};
Gdal& g(){static Gdal api;return api;}
using Handle=std::unique_ptr<void,void(*)(void*)>;
void closeDs(H p){g().GDALClose(p);}
void require(bool ok,S msg){if(!ok)throw std::runtime_error(msg);}
cv::Mat read(H band,cv::Size size,bool real=false){
    cv::Mat m(size,real?CV_32F:CV_8U);
    require(band&&g().GDALRasterIO(band,0,0,0,size.width,size.height,m.data,m.cols,m.rows,real?6:1,0,0)==0,"波段读取失败");
    return m;
}
Handle blank(const GeoRaster& grid){
    require(grid.referenced,"影像缺少空间参考");
    Handle out(g().GDALCreate(g().GDALGetDriverByName("MEM"),"",grid.size.width,grid.size.height,1,1,nullptr),closeDs);
    auto gt=grid.affine;
    require(out&&!g().GDALSetGeoTransform(out.get(),gt.data())&&!g().GDALSetProjection(out.get(),grid.crs.c_str()),"目标网格创建失败");
    return out;
}
struct Transform {
    Handle local,world,operation;
    Transform(const GeoRaster& grid,bool inverse):
        local(g().OSRNewSpatialReference(grid.crs.c_str()),g().OSRDestroySpatialReference),
        world(g().OSRNewSpatialReference(nullptr),g().OSRDestroySpatialReference),
        operation(nullptr,g().OCTDestroyCoordinateTransformation){
        require(grid.referenced&&local&&world&&!g().OSRImportFromEPSG(world.get(),4326),"坐标系无效");
        g().OSRSetAxisMappingStrategy(local.get(),0);
        g().OSRSetAxisMappingStrategy(world.get(),0);
        operation.reset(inverse?g().OCTNewCoordinateTransformation(world.get(),local.get()):
                               g().OCTNewCoordinateTransformation(local.get(),world.get()));
        require(bool(operation),"坐标转换失败");
    }
};
}
GeoRaster::GeoRaster(std::string data):bytes(std::move(data)){
    static std::atomic<unsigned> seq{0};
    key="/vsimem/survey-"+std::to_string(++seq);
    auto file=g().VSIFileFromMemBuffer(key.c_str(),reinterpret_cast<uchar*>(bytes.data()),bytes.size(),0);
    require(file!=nullptr,"空影像");
    g().VSIFCloseL(file);
    ds=g().GDALOpen(key.c_str(),0);
    try{init();}catch(...){if(ds)closeDs(ds);g().VSIUnlink(key.c_str());throw;}
}
GeoRaster::~GeoRaster(){closeDs(ds);g().VSIUnlink(key.c_str());}
void GeoRaster::init(){
    require(ds,"GDAL 无法打开影像");
    size={g().GDALGetRasterXSize(ds),g().GDALGetRasterYSize(ds)};
    bands=g().GDALGetRasterCount(ds);
    require(bands>0&&double(size.width)*size.height<=16000000,"波段或影像尺寸无效");
    crs=g().GDALGetProjectionRef(ds);
    referenced=!crs.empty()&&g().GDALGetGeoTransform(ds,affine.data())==0;
}
double GeoRaster::pixelArea()const{
    if(!referenced)return NAN;
    Handle s(g().OSRNewSpatialReference(crs.c_str()),g().OSRDestroySpatialReference);
    if(!s||!g().OSRIsProjected(s.get()))return NAN;
    double unit=g().OSRGetLinearUnits(s.get(),nullptr);
    return std::abs(affine[1]*affine[5]-affine[2]*affine[4])*unit*unit;
}
cv::Mat GeoRaster::valid()const{
    return read(g().GDALGetMaskBand(g().GDALGetRasterBand(ds,1)),size)>0;
}
cv::Mat GeoRaster::stretched(int red,int green,int blue)const{
    std::vector<cv::Mat> planes;
    for(int i:{blue,green,red}){
        auto values=band(i);
        std::vector<float> sorted;
        for(float v:cv::Mat_<float>(values))if(std::isfinite(v))sorted.push_back(v);
        require(!sorted.empty(),"波段没有有效值");
        auto percentile=[&](double fraction){
            auto k=static_cast<size_t>((sorted.size()-1)*fraction);
            std::nth_element(sorted.begin(),sorted.begin()+k,sorted.end());
            return sorted[k];
        };
        double lo=percentile(.02),hi=percentile(.98);
        cv::Mat plane;
        double scale=255/std::max(hi-lo,1e-5);
        values.convertTo(plane,CV_8U,scale,-lo*scale);
        planes.push_back(plane);
    }
    cv::Mat out;cv::merge(planes,out);return out;
}
std::array<double,2> GeoRaster::world(double x,double y)const{
    require(x>=0&&x<=size.width&&y>=0&&y<=size.height,"位置超出影像");
    Transform transform(*this,false);
    double lon=affine[0]+x*affine[1]+y*affine[2],lat=affine[3]+x*affine[4]+y*affine[5];
    require(g().OCTTransform(transform.operation.get(),1,&lon,&lat,nullptr),"坐标转换失败");
    return {lon,lat};
}
bool GeoRaster::byteRgb()const{
    if(bands<3)return false;
    for(int i=1;i<=3;i++)if(g().GDALGetRasterDataType(g().GDALGetRasterBand(ds,i))!=1)return false;
    return true;
}
cv::Mat GeoRaster::rgb()const{
    require(bands>=1,"没有影像波段");
    std::vector<cv::Mat> m;
    for(int i:{3,2,1}){
        auto band=g().GDALGetRasterBand(ds,bands>=3?i:1);
        if(g().GDALGetRasterDataType(band)==1){m.push_back(read(band,size));continue;}
        auto plane=read(band,size,true);
        auto mask=read(g().GDALGetMaskBand(band),size);
        cv::Mat scaled;
        cv::normalize(plane,scaled,0,255,cv::NORM_MINMAX,CV_8U,mask);
        m.push_back(scaled);
    }
    cv::Mat result;cv::merge(m,result);return result;
}
cv::Mat GeoRaster::align(const GeoRaster& source,const cv::Mat& mask)const{
    require(mask.size()==source.size&&mask.type()==CV_8U,"掩膜尺寸不匹配");
    auto src=blank(source),dst=blank(*this);
    require(!g().GDALRasterIO(g().GDALGetRasterBand(src.get(),1),1,0,0,mask.cols,mask.rows,mask.data,mask.cols,mask.rows,1,0,0),"栅格写入失败");
    require(!g().GDALReprojectImage(src.get(),nullptr,dst.get(),nullptr,0,0,0,nullptr,nullptr,nullptr),"重投影失败");
    return read(g().GDALGetRasterBand(dst.get(),1),size);
}
std::string GeoRaster::alignedTiff(const GeoRaster& source)const{
    require(referenced&&source.referenced,"需要地理坐标系");
    require(1LL*size.width*size.height*source.bands<=64000000,"目标影像过大");
    require(cv::countNonZero(valid()&align(source,source.valid()))>0,"无共同有效区域");
    struct TempFile {
        std::string path;
        ~TempFile(){g().VSIUnlink(path.c_str());}
    } output{key+"-out.tif"};
    int type=g().GDALGetRasterDataType(g().GDALGetRasterBand(source.ds,1));
    Handle dst(g().GDALCreate(g().GDALGetDriverByName("GTiff"),output.path.c_str(),size.width,size.height,source.bands,type,nullptr),closeDs);
    auto transform=affine;
    require(dst&&!g().GDALSetProjection(dst.get(),crs.c_str())&&!g().GDALSetGeoTransform(dst.get(),transform.data()),"无法创建目标网格");
    require(!g().GDALReprojectImage(source.ds,nullptr,dst.get(),nullptr,0,0,0,nullptr,nullptr,nullptr),"重投影失败");
    dst.reset();
    unsigned long long length=0;
    auto p=g().VSIGetMemFileBuffer(output.path.c_str(),&length,0);
    require(p&&length,"无法生成 GeoTIFF");
    return std::string(reinterpret_cast<char*>(p),length);
}
std::array<double,4> GeoRaster::extent()const{
    Transform transform(*this,false);
    double x[84],y[84];
    for(int i=0;i<84;i++){
        int edge=i/21;
        double t=(i%21)/20.;
        double u=(edge<2?t:edge-2)*size.width,v=(edge<2?edge:t)*size.height;
        x[i]=affine[0]+u*affine[1]+v*affine[2];
        y[i]=affine[3]+u*affine[4]+v*affine[5];
    }
    require(g().OCTTransform(transform.operation.get(),84,x,y,nullptr),"范围转换失败");
    for(int i=0;i<84;i++)require(std::isfinite(x[i])&&std::isfinite(y[i]),"坐标无效");
    auto lon=std::minmax_element(x,x+84),lat=std::minmax_element(y,y+84);
    return {*lon.first,*lat.first,*lon.second,*lat.second};
}
cv::Mat GeoRaster::worldcover()const{
    Transform transform(*this,false);
    double x[4],y[4];
    for(int i=0;i<4;i++){
        int u=(i&1)?size.width:0,v=(i&2)?size.height:0;
        x[i]=affine[0]+u*affine[1]+v*affine[2];
        y[i]=affine[3]+u*affine[4]+v*affine[5];
    }
    require(g().OCTTransform(transform.operation.get(),4,x,y,nullptr),"范围计算失败");
    auto bounds=[](double* a){return std::pair<int,int>{int(std::floor(*std::min_element(a,a+4)/3))*3,int(std::ceil(*std::max_element(a,a+4)/3))*3};};
    auto lon=bounds(x),lat=bounds(y);
    require(lon.second-lon.first<=6&&lat.second-lat.first<=6,"参考范围过大");
    cv::Mat ref=cv::Mat::zeros(size,CV_8U);
    for(int i=lat.first;i<lat.second;i+=3)for(int j=lon.first;j<lon.second;j+=3){
        char name[80];
        std::snprintf(name,sizeof name,"ESA_WorldCover_10m_2021_v200_%c%02d%c%03d_Map.tif",i<0?'S':'N',std::abs(i),j<0?'W':'E',std::abs(j));
        auto url=std::string("/vsicurl/https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/")+name;
        Handle tile(g().GDALOpen(url.c_str(),0),closeDs);
        if(!tile)continue;
        auto dst=blank(*this);
        if(g().GDALReprojectImage(tile.get(),nullptr,dst.get(),nullptr,0,0,0,nullptr,nullptr,nullptr))continue;
        auto v=read(g().GDALGetRasterBand(dst.get(),1),size);
        v.copyTo(ref,v);
    }
    return ref;
}
cv::Mat GeoRaster::band(int index)const{
    require(index>0&&index<=bands,"所选波段不存在");
    auto b=g().GDALGetRasterBand(ds,index);
    auto out=read(b,size,true);
    out.setTo(NAN,read(g().GDALGetMaskBand(b),size)==0);
    return out;
}
bool GeoRaster::validGeometry(const std::string& json){
    Handle geom(g().OGR_G_CreateGeometryFromJson(json.c_str()),g().OGR_G_DestroyGeometry);
    return geom&&!g().OGR_G_IsEmpty(geom.get())&&g().OGR_G_IsValid(geom.get());
}
cv::Mat GeoRaster::rasterize(const std::string& json)const{
    auto target=blank(*this);
    Transform transform(*this,true);
    Handle geometry(g().OGR_G_CreateGeometryFromJson(json.c_str()),g().OGR_G_DestroyGeometry);
    require(geometry&&!g().OGR_G_Transform(geometry.get(),transform.operation.get()),"地块几何无效");
    H geom=geometry.get();
    int band=1;double value=1;
    require(!g().GDALRasterizeGeometries(target.get(),1,&band,1,&geom,nullptr,nullptr,&value,nullptr,nullptr,nullptr),"裁剪失败");
    return read(g().GDALGetRasterBand(target.get(),1),size)>0;
}
double GeoRaster::medianIndex(const std::string& json,int red,int nir)const{
    require(red!=nir&&red>0&&nir>0&&red<=bands&&nir<=bands,"红光与近红外波段无效");
    auto region=rasterize(json);
    H rb=g().GDALGetRasterBand(ds,red),nb=g().GDALGetRasterBand(ds,nir);
    auto a=read(rb,size,true),b=read(nb,size,true);
    auto valid1=read(g().GDALGetMaskBand(rb),size),valid2=read(g().GDALGetMaskBand(nb),size);
    std::vector<double> values;
    for(int i=0;i<size.area();++i)if(region.data[i]&&valid1.data[i]&&valid2.data[i]){
        double r=a.ptr<float>()[i],n=b.ptr<float>()[i];
        if(std::isfinite(r+n)&&r+n>0)values.push_back((n-r)/(n+r));
    }
    if(values.empty())return NAN;
    std::sort(values.begin(),values.end());
    return (values[values.size()/2]+values[(values.size()-1)/2])/2;
}
}
