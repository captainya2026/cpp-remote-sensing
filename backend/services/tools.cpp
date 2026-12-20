#include "../engine/evaluation.hpp"
#include "../algorithms/validation.hpp"
#include "../database/database.hpp"
#include "../gis/geodata.hpp"
#include "../engine/image_engine.hpp"
#include "../gis/spectral_engine.hpp"
#include <httplib.h>
#include <fstream>
#include <opencv2/imgproc.hpp>
#include <opencv2/imgcodecs.hpp>
std::string scenePrediction(const cv::Mat&);
namespace remote {
namespace {
using namespace std;
void coordinates(const Json& v){
    if(!v.is_array()||v.empty())throw invalid_argument("空坐标");
    if(v.front().is_array()){for(auto& p:v)coordinates(p);return;}
    if(v.size()<2||abs(v.at(0).get<double>())>180||abs(v.at(1).get<double>())>90)
        throw invalid_argument("需要 WGS84 经纬度");
}
Json geometry(const string& content,const string& kind){
    auto doc=Json::parse(content);
    auto items=doc.at("type")=="FeatureCollection"?doc.at("features"):Json::array({doc});
    Json result=Json::array();
    for(auto& item:items){
        auto& g=item.at("type")=="Feature"?item.at("geometry"):item;
        auto type=g.at("type");
        if(kind=="道路"?(type!="LineString"&&type!="MultiLineString"):(type!="Polygon"&&type!="MultiPolygon"))
            throw invalid_argument("几何类型不匹配");
        coordinates(g.at("coordinates"));
        if(!GeoRaster::validGeometry(g.dump()))throw invalid_argument("几何拓扑无效");
        result.push_back(g);
    }
    if(result.empty())throw invalid_argument("缺少几何对象");
    return {{"type","GeometryCollection"},{"geometries",result}};
}
class Library{
    Database db{true};
public:
    Library(){
        db.exec("CREATE TABLE IF NOT EXISTS notes(id INTEGER PRIMARY KEY,image_id INTEGER,x INTEGER,y INTEGER,note TEXT);"
                "CREATE INDEX IF NOT EXISTS idx_review_image ON notes(image_id,id);"
                "CREATE TABLE IF NOT EXISTS materials(id INTEGER PRIMARY KEY,name TEXT,kind TEXT,content BLOB,UNIQUE(name,kind));"
                "CREATE TABLE IF NOT EXISTS reports(id INTEGER PRIMARY KEY,created TEXT,image_id INTEGER,title TEXT,body TEXT)");
    }
    Json list(){
        Statement q(db.db,"SELECT id,name,kind,length(content) FROM materials ORDER BY id DESC");
        Json out=Json::array();
        while(q.step())out.push_back({q.number(0),q.text(1),q.text(2),q.number(3)});
        return out;
    }
    Json add(const httplib::Request& r){
        auto f=r.form.get_file("file");
        auto kind=r.form.get_field("kind");
        if(f.content.empty()||f.filename.empty()||f.filename.size()>250)throw invalid_argument("文件或名称无效");
        if(kind=="参考掩膜"){
            auto a=cv::imdecode(vector<uchar>(f.content.begin(),f.content.end()),cv::IMREAD_GRAYSCALE);
            if(a.empty()||cv::countNonZero((a!=0)&(a!=255)))throw invalid_argument("需要二值掩膜");
        }else if(kind=="道路"||kind=="地块"||kind=="保护区")geometry(f.content,kind);
        else throw invalid_argument("资料类别无效");
        Statement q(db.db,"INSERT OR IGNORE INTO materials(name,kind,content) VALUES(?,?,?)");
        q.bind(1,f.filename);q.bind(2,kind);q.blob(3,f.content);q.step();
        if(!sqlite3_changes(db.db))throw invalid_argument("同类资料名称重复");
        return {{"id",sqlite3_last_insert_rowid(db.db)}};
    }
    string data(Id id,string kind=""){
        Statement q(db.db,"SELECT content,kind FROM materials WHERE id=?");
        q.bind(1,id);
        if(!q.step()||(!kind.empty()&&q.text(1)!=kind))throw invalid_argument("找不到匹配的资料");
        return q.bytes(0);
    }
    Json reviews(const Json& request){
        Id image=request.at("image");
        Database catalog;
        Statement src(catalog.db,"SELECT preview FROM images WHERE id=?");
        src.bind(1,image);
        if(!src.step())throw invalid_argument("请选择有效影像");
        if(request.contains("note")){
            auto size=ImageEngine::decode(src.bytes(0)).size();
            int x=request.at("x"),y=request.at("y");
            string text=request.at("note");
            if(x<0||y<0||x>=size.width||y>=size.height||text.size()>3000||
               text.find_first_not_of(" \t\r\n")==string::npos)throw invalid_argument("核查位置或意见无效");
            Statement insert(db.db,"INSERT INTO notes(image_id,x,y,note) VALUES(?,?,?,?)");
            insert.bind(1,image);insert.bind(2,x);insert.bind(3,y);insert.bind(4,text);insert.step();
        }
        if(request.contains("remove")){
            Statement del(db.db,"DELETE FROM notes WHERE image_id=? AND id=?");
            del.bind(1,image);del.bind(2,request.at("remove").get<Id>());del.step();
        }
        Statement q(db.db,"SELECT id,x,y,note FROM notes WHERE image_id=? ORDER BY id DESC");
        q.bind(1,image);
        Json rows=Json::array();
        while(q.step())rows.push_back({q.number(0),q.number(1),q.number(2),q.text(3)});
        return rows;
    }
    string roads(const Json& request){
        Database catalog;
        Statement q(catalog.db,"SELECT original,preview FROM images WHERE id=?");
        q.bind(1,request.at("image").get<Id>());
        if(!q.step())throw invalid_argument("请选择有效影像");
        Id mid=request.at("material");
        cv::Mat mask;
        if(mid){
            GeoRaster src(q.bytes(0));
            mask=src.rasterize(geometry(data(mid,"道路"),"道路").dump());
            mask&=src.valid();
        }else mask=ImageEngine::segment(Model::Road,ImageEngine::decode(q.bytes(1)));
        const double scale=min(1.,640./max(mask.cols,mask.rows));
        cv::Mat roadGrid;
        cv::resize(mask>0,roadGrid,{max(1,cvRound(mask.cols*scale)),max(1,cvRound(mask.rows*scale))},0,0,cv::INTER_AREA);
        if(!cv::countNonZero(roadGrid))throw invalid_argument("当前范围未找到道路");
        return ImageEngine::png(roadGrid>0);
    }
    void archive(Id image,string title,const Json& data){
        Statement q(db.db,"INSERT INTO reports(created,image_id,title,body) VALUES(datetime('now'),?,?,?)");
        q.bind(1,image);q.bind(2,title);q.bind(3,data.dump());q.step();
    }
};
void analyze(const Json& args,httplib::Response& res){
    Database db;
    Id id=args.at("image");
    Statement q(db.db,"SELECT original FROM images WHERE id=?");
    q.bind(1,id);
    if(!q.step())throw invalid_argument("影像不存在");
    GeoRaster geo(q.bytes(0));
    Library library;
    bool fence=args.at("mode")=="保护区";
    auto zone=geo.valid();
    Id mid=args.at("material");
    if(mid){
        string kind=fence?"保护区":"地块";
        zone&=geo.rasterize(geometry(library.data(mid,kind),kind).dump());
    }
    if(!cv::countNonZero(zone))throw invalid_argument("影像与范围没有共同有效像素");
    Json stats={{"image",id},{"material",mid}};
    cv::Mat output;
    if(fence){
        if(!mid)throw invalid_argument("请选择保护区");
        Id task=args.at("task");
        Statement b(db.db,"SELECT result FROM tasks WHERE id=? AND image_id=? AND requested_threshold='buildings' AND state='completed'");
        b.bind(1,task);b.bind(2,id);
        if(!b.step())throw invalid_argument("请选择该影像已完成的建筑任务");
        auto bytes=b.bytes(0);
        auto mask=cv::imdecode(vector<uchar>(bytes.begin(),bytes.end()),cv::IMREAD_GRAYSCALE);
        if(mask.size()!=geo.size)throw invalid_argument("网格不一致");
        output=mask&zone;
        auto metrics=MathematicalAnalysis::components(output);
        stats["task"]=task;stats["pixels"]=metrics["total"];stats["count"]=metrics["regions"];
        stats["areas"]=metrics["areas"];
        stats["sqm"]=geo.pixelArea()*cv::countNonZero(output);
    }else{
        using Engine=analysis::SpectralEngine;
        int index=args.at("index");
        if(index<0||index>4)throw invalid_argument("未知指数");
        auto cuts=args.at("cuts").get<array<double,3>>();
        if(!(cuts[0]<cuts[1]&&cuts[1]<cuts[2]))throw invalid_argument("分级阈值应递增");
        auto bands=args.at("bands").get<array<int,4>>();
        vector<Engine::Pixel> pixels(geo.size.area(),Engine::Pixel{});
        for(int i=0;i<4;++i){
            if(index==0?i==3:(i!=3&&i!=((index==2||index==3)?1:0)))continue;
            auto a=geo.band(bands[i]);
            for(size_t j=0;j<pixels.size();j++)pixels[j][i]=a.ptr<float>()[j];
        }
        if(index&&bands[3]==bands[index==2||index==3?1:0])throw invalid_argument("请选择不同波段");
        auto result=Engine().run(static_cast<Engine::Index>(index),pixels);
        if(!result.identical)throw runtime_error("并行计算结果不一致");
        array<int,4> counts{};
        cv::Vec3b palette[]={{95,150,190},{128,205,220},{104,177,126},{84,119,40}};
        output=cv::Mat(geo.size,CV_8UC3,cv::Scalar(235,230,224));
        int valid=0;
        for(size_t j=0;j<pixels.size();++j){
            float v=result.values[j];
            if(!zone.data[j]||!isfinite(v))continue;
            int level=int(upper_bound(cuts.begin(),cuts.end(),v)-cuts.begin());
            output.ptr<cv::Vec3b>()[j]=palette[level];counts[level]++;valid++;
        }
        if(!valid)throw invalid_argument("没有可分级的有效像素");
        stats["counts"]=counts;stats["valid"]=valid;stats["cuts"]=cuts;
        stats["index"]=index;stats["bands"]=bands;stats["ms"]=result.ms;
    }
    auto png=ImageEngine::png(output);
    if(args.value("archive",false))library.archive(id,fence?"保护区核查":"光谱分级",stats);
    stats.erase("areas");
    res.set_header("X-Analysis",stats.dump());
    res.set_content(png,"image/png");
}
void quality(const httplib::Request& r,httplib::Response& res){
    auto mask=[&](string name){
        auto bytes=r.form.get_file(name).content;
        auto m=cv::imdecode(vector<uchar>(bytes.begin(),bytes.end()),cv::IMREAD_GRAYSCALE);
        if(m.empty()||cv::countNonZero((m!=0)&(m!=255)))throw invalid_argument("请选择 0/255 二值掩膜");
        return m;
    };
    auto raw=mask("prediction");
    int minimum=stoi(r.form.get_field("minimum")),radius=stoi(r.form.get_field("radius"));
    if(minimum<1||minimum>100000||radius<0||radius>8)throw invalid_argument("检查修整参数");
    auto cleaned=ImageEngine::clean(raw.clone(),radius,minimum);
    if(r.form.has_file("reference")&&!r.form.get_file("reference").content.empty()){
        auto ref=mask("reference");
        if(raw.size()!=ref.size())throw invalid_argument("参考掩膜尺寸不一致");
        auto region=audit::zone(raw.size(),{});
        auto metrics=[&](const cv::Mat& m){
            auto v=audit::evaluate(m,ref,region);
            return Json::array({v.iou,v.f1,v.kappa,v.precision,v.recall,v.tp,v.fp,v.fn,v.tn});
        };
        res.set_header("X-Quality",Json::array({metrics(raw),metrics(cleaned)}).dump());
    }
    res.set_content(ImageEngine::png(cleaned),"image/png");
}
Json scenes(const Json& args){
    Database db;
    Statement q(db.db,"SELECT original FROM images WHERE id=?");
    q.bind(1,args.at("image").get<Id>());
    if(!q.step())throw invalid_argument("未找到影像");
    GeoRaster src(q.bytes(0));
    if(!src.byteRgb())throw invalid_argument("请选择 8 位 RGB 影像");
    int cols=src.size.width/64,rows=src.size.height/64;
    if(!cols||!rows)throw invalid_argument("需要至少 64 × 64 像素");
    int offset=args.value("offset",0);
    if(offset<0||offset>=cols*rows)throw invalid_argument("窗口位置无效");
    auto rgb=src.rgb(),valid=src.valid();
    Json out=Json::array();
    for(int i=offset;i<min(offset+16,cols*rows);++i){
        int x=i%cols*64,y=i/cols*64;
        cv::Rect tile(x,y,64,64);
        if(cv::countNonZero(valid(tile))!=4096){out.push_back({x,y,"NoData",nullptr});continue;}
        auto best=Json::parse(scenePrediction(rgb(tile))).at("predictions").at(0);
        out.push_back({x,y,best.at("label"),best.at("probability")});
    }
    return {{"rows",out},{"total",cols*rows}};
}
Json boundary(const Json& args){
    Database db;
    Statement q(db.db,"SELECT original FROM images WHERE id=?");
    q.bind(1,args.at("image").get<Id>());
    if(!q.step())throw invalid_argument("请选择有效影像");
    GeoRaster src(q.bytes(0));
    const auto& points=args.at("points");
    if(!points.is_array()||points.size()<3||points.size()>128)throw invalid_argument("边界需要 3 至 128 个顶点");
    Json ring=Json::array();
    for(auto& p:points)ring.push_back(src.world(p.at(0),p.at(1)));
    ring.push_back(Json(ring.at(0)));
    Json polygon={{"type","Polygon"},{"coordinates",Json::array({ring})}};
    geometry(polygon.dump(),"地块");
    return polygon;
}
Json archives(){
    Database db(true);
    Statement q(db.db,"SELECT created,image_id,title,body FROM reports ORDER BY id DESC");
    Json rows=Json::array();
    while(q.step())rows.push_back({q.text(0),q.number(1),q.text(2),q.text(3)});
    return rows;
}
Json downloads(){
    Database db;
    Json config;ifstream(app::root/"config"/"teaching.json")>>config;
    config["offline"]=app::portable;
    config["jobs"]=Json::array();
    Statement q(db.db,"SELECT id,params,status,detail FROM runs WHERE kind='下载' ORDER BY id DESC LIMIT 10");
    while(q.step())config["jobs"].push_back({q.number(0),q.text(1),q.text(2),q.text(3)});
    return config;
}
}
}
remote::Json registeredPlot(remote::Id id){
    return remote::geometry(remote::Library().data(id,"地块"),"地块").at("geometries");
}
void register_tools(httplib::Server& server){
    using namespace remote;
    Library init;
    server.Post("/tools/([a-z]+)",[](const httplib::Request& r,httplib::Response& res){
        try{
            auto op=r.matches[1].str();
            Json result;
            if(op=="validate")result=GroupValidation::run(FarmStudy::training());
            else if(op=="materials")result=Library().list();
            else if(op=="add")result=Library().add(r);
            else if(op=="downloads")result=downloads();
            else if(op=="boundary")result=boundary(Json::parse(r.body));
            else if(op=="archives")result=archives();
            else if(op=="quality"){quality(r,res);return;}
            else if(op=="scenes")result=scenes(Json::parse(r.body));
            else if(op=="reviews")result=Library().reviews(Json::parse(r.body));
            else if(op=="roads"){res.set_content(Library().roads(Json::parse(r.body)),"image/png");return;}
            else if(op=="analyze"){analyze(Json::parse(r.body),res);return;}
            else throw std::invalid_argument("未知操作");
            res.set_content(result.dump(),"application/json");
        }catch(const std::exception& e){
            res.status=400;res.set_content(Json{{"error",e.what()}}.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
        }
    });
    server.Get(R"(/tools/material/([0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        try{res.set_content(Library().data(std::stoll(r.matches[1].str())),"application/octet-stream");}
        catch(const std::exception&){res.status=404;}
    });
}
