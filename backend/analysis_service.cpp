#include "farm_study.hpp"
#include <opencv2/imgcodecs.hpp>
#include "worker_pool.hpp"
#define NOMINMAX
#include "database.hpp"
#include "image_engine.hpp"
#include "geodata.hpp"
#include "batch_input.hpp"
#include "mask_analysis.hpp"
#include <httplib.h>
#include <winhttp.h>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <atomic>
#include <iostream>
#include <fstream>
remote::Json registeredPlot(remote::Id);
namespace remote {
using namespace std;
namespace {
void configure(Database& db){
    db.exec("PRAGMA busy_timeout=15000;PRAGMA foreign_keys=ON;");
}
struct Image {
    string date,original,preview;
    static Image get(Database& db,Id id){
        Statement s(db.db,"SELECT captured,original,preview FROM images WHERE id=?");
        s.bind(1,id);
        if(!s.step())throw invalid_argument("输入影像不存在");
        return {s.text(0),s.bytes(1),s.bytes(2)};
    }
};
struct Output{Json detail;string png;};
class TeachingSource {
    Json config;
    static string fetch(const string& path){
        using Handle=unique_ptr<void,decltype(&WinHttpCloseHandle)>;
        Handle client(WinHttpOpen(L"Survey/1",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0),WinHttpCloseHandle);
        if(!client)throw runtime_error("网络初始化失败");
        WinHttpSetTimeouts(client.get(),10000,10000,20000,60000);
        Handle connection(WinHttpConnect(client.get(),L"planetarycomputer.microsoft.com",443,0),WinHttpCloseHandle);
        wstring route(path.begin(),path.end());
        Handle request(WinHttpOpenRequest(connection.get(),L"GET",route.c_str(),nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE),WinHttpCloseHandle);
        if(!request||!WinHttpSendRequest(request.get(),nullptr,0,nullptr,0,0,0)||!WinHttpReceiveResponse(request.get(),nullptr))
            throw runtime_error("NAIP 数据源连接失败");
        DWORD status=0,size=sizeof status;
        WinHttpQueryHeaders(request.get(),WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr);
        if(status!=200)throw runtime_error("NAIP HTTP "+to_string(status));
        string bytes;
        char buf[32768];DWORD count;
        for(;;){
            if(!WinHttpReadData(request.get(),buf,sizeof buf,&count))throw runtime_error("下载中断");
            if(!count)break;
            bytes.append(buf,count);
            if(bytes.size()>32*1024*1024)throw runtime_error("样区文件过大");
        }
        return bytes;
    }
public:
    TeachingSource(){
        ifstream in(app::root/"teaching.json");
        in>>config;
    }
    Id download(Database& db,string area,string date)const{
        string scene=config.at("products").at(date),bounds=config.at("areas").at(area);
        string product=scene+"-"+area;
        auto existing=[&]()->Id{
            Statement s(db.db,"SELECT image FROM products WHERE source='NAIP' AND product=?");
            s.bind(1,product);return s.step()?s.number(0):0;
        };
        if(auto id=existing())return id;
        string size=area=="Ames 城乡交界"?"1536x1152":"512x512";
        auto content=fetch("/api/data/v1/item/bbox/"+bounds+"/"+size+".tif?collection=naip&item="+scene+"&assets=image");
        GeoRaster raster(content);
        if(!raster.referenced||raster.bands<4||!cv::countNonZero(raster.valid()))throw runtime_error("无有效覆盖");
        auto png=ImageEngine::png(raster.rgb());
        db.exec("BEGIN IMMEDIATE");
        try{
            if(auto id=existing()){db.exec("COMMIT");return id;}
            Statement s(db.db,"INSERT INTO images(id,name,area,captured,original,preview) SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'");
            s.bind(1,"NAIP "+area+" "+date);s.bind(2,area);s.bind(3,date);s.blob(4,content);s.blob(5,png);s.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            Statement p(db.db,"INSERT INTO products(source,product,bounds,image) VALUES('NAIP',?,?,?)");
            p.bind(1,product);p.bind(2,bounds);p.bind(3,id);p.step();
            db.exec("COMMIT");
            return id;
        }catch(...){db.exec("ROLLBACK");throw;}
    }
};

class SurveyTasks {
    TeachingSource source;
    Output extraction(Database& db,Id id,bool road){
        auto img=Image::get(db,id);
        auto classes=ImageEngine::segment(road?Model::Road:Model::LandCover,ImageEngine::decode(img.preview));
        if(road)return {{{"候选道路像素",cv::countNonZero(classes)},{"模型","Deepness Roads · C++ ONNX Runtime"}},ImageEngine::png(classes)};
        cv::Mat mask=(classes==10)|(classes==11);
        Json info={{"模型","FLAIR-INC 10+11"},{"核验方式","缺少坐标或非 2021 年，仅使用模型候选"}};
        if(app::portable)info["核验方式"]="离线模型候选，未联网核验 WorldCover";
        int valid=mask.rows*mask.cols;
        try{
            GeoRaster geo(img.original);
            if(geo.size==mask.size()){
                auto zone=geo.valid();
                valid=cv::countNonZero(zone);
                mask.setTo(0,zone==0);
                int raw=cv::countNonZero(mask);
                info["原始候选像素"]=raw;
                if(raw==0||raw==valid)info["复核提示"]="模型判为单一类别，请核对原始影像与实地标签。";
                if(!app::portable&&geo.referenced&&img.date.rfind("2021-",0)==0){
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
    Output change(Database& db,Id first,Id second){
        auto a=Image::get(db,first),b=Image::get(db,second);
        if(a.date.empty()||a.date>=b.date)throw invalid_argument("请按采集日期选择前后期");
        GeoRaster x(a.original),y(b.original);
        cv::Mat zone=x.valid()&x.align(y,y.valid());
        if(!cv::countNonZero(zone))throw invalid_argument("无公共有效区");
        auto left=ImageEngine::clean(ImageEngine::segment(Model::Building,ImageEngine::decode(a.preview)),0,8);
        auto right=x.align(y,ImageEngine::clean(ImageEngine::segment(Model::Building,ImageEngine::decode(b.preview)),0,8));
        if(left.size()!=zone.size())throw invalid_argument("前期影像和网格不匹配");
        auto stats=compare_masks(left&zone,right&zone);
        cv::Vec3b colors[]={{238,235,230},{43,113,235},{209,125,38},{84,133,55}};
        cv::Mat out=cv::Mat::zeros(zone.size(),CV_8UC3);
        for(int i=0;i<zone.rows;i++)for(int j=0;j<zone.cols;j++)
            if(zone.at<uchar>(i,j))out.at<cv::Vec3b>(i,j)=colors[stats.classes.at<uchar>(i,j)];
        return {{{"橙色新增",stats.counts[1]},{"蓝色减少",stats.counts[2]},{"绿色共有",stats.counts[3]},
                 {"公共有效像素",cv::countNonZero(zone)}},ImageEngine::png(out)};
    }
    Output predict(Database& db,string kind,Id id){
        map<Id,Json> rows;
        Statement q(db.db,"SELECT id,meta FROM samples WHERE kind=?");
        q.bind(1,kind);
        while(q.step())rows.emplace(q.number(0),Json::parse(q.text(1)));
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
public:
    Output execute(Database& db,string kind,const Json& args){
        if(kind=="下载")return {{{"入库影像",source.download(db,args.at(0),args.at(1))}},{}};
        Id id=args.at(0);
        if(kind=="道路提取"||kind=="耕地提取")return extraction(db,id,kind=="道路提取");
        if(kind=="变化监测")return change(db,id,args.at(1));
        if(kind=="作物分类"||kind=="作物估产")return predict(db,kind,id);
        throw invalid_argument("不支持的任务");
    }
};
class JobCatalog {
    Database db;
    std::map<Id,std::string> images;
    static std::string category(const std::string& raw){
        static const std::map<std::string,std::string> aliases={
            {"公开分类实验","作物分类"},{"自有影像分类","作物分类"},
            {"自有影像估产","作物估产"},{"大麦跨年估产","作物估产"},{"小麦估产验证","作物估产"}};
        auto it=aliases.find(raw);
        return it==aliases.end()?raw:it->second;
    }
    std::string describe(const std::string& kind,const std::string& raw){
        auto args=Json::parse(raw,nullptr,false);
        if(!args.is_array())return raw;
        std::string source;
        for(auto& a:args){
            if(!source.empty())source+=" → ";
            if(a.is_number_integer()){
                auto id=a.get<Id>();
                if(kind=="作物分类"||kind=="作物估产")source+="样本 "+std::to_string(id);
                else source+=images.count(id)?images.at(id):std::to_string(id);
            }else source+=a.is_string()?a.get<std::string>():a.dump();
        }
        return source;
    }
public:
    Json list(){
        Json rows=Json::array();
        Statement names(db.db,"SELECT id,name FROM images");
        while(names.step())images.emplace(names.number(0),names.text(1));
        Statement runs(db.db,"SELECT id,kind,params,status,COALESCE(code,'S'||id) FROM runs ORDER BY id DESC");
        while(runs.step()){
            auto kind=category(runs.text(1));
            static const std::set<std::string> allowed={"建筑物提取","道路提取","耕地提取","变化监测","作物分类","作物估产"};
            if(allowed.count(kind))rows.push_back({"S",runs.number(0),runs.text(4),kind,describe(kind,runs.text(2)),runs.text(3)});
        }
        Statement builds(db.db,R"(SELECT t.id,COALESCE(t.code,CAST(t.id AS TEXT)),i.name,
            CASE t.state WHEN 'queued' THEN '排队' WHEN 'running' THEN '运行中'
            WHEN 'completed' THEN '完成' WHEN 'failed' THEN '失败' ELSE t.state END
            FROM tasks t JOIN building_cases b ON b.task=t.id JOIN images i ON i.id=t.image_id
            WHERE t.requested_threshold='buildings' ORDER BY t.id DESC)");
        while(builds.step())rows.push_back({"B",builds.number(0),builds.text(1),"建筑物提取",builds.text(2),builds.text(3)});
        return rows;
    }
};
class Scheduler : public analysis::JobSource {
    SurveyTasks tasks;
    bool process(Database& db){
        Id id;
        string kind,params;
        {
            Statement q(db.db,"SELECT id,kind,params FROM runs WHERE status='排队' ORDER BY id LIMIT 1");
            if(!q.step())return false;
            id=q.number(0);kind=q.text(1);params=q.text(2);
        }
        Statement claim(db.db,"UPDATE runs SET status='运行中' WHERE id=? AND status='排队'");
        claim.bind(1,id);claim.step();
        if(!sqlite3_changes(db.db))return true;
        string detail,blob,status="完成";
        try{
            auto output=tasks.execute(db,kind,Json::parse(params));
            detail=output.detail.dump();
            blob=std::move(output.png);
        }catch(const exception& ex){
            status="失败";
            detail=Json{{"失败原因",ex.what()}}.dump(-1,' ',false,Json::error_handler_t::replace);
        }
        Statement finish(db.db,"UPDATE runs SET status=?,detail=?,result=? WHERE id=?");
        finish.bind(1,status);finish.bind(2,detail);
        if(!blob.empty())finish.blob(3,blob);
        finish.bind(4,id);finish.step();
        return true;
    }
    bool processOne() override{
        Database db;configure(db);
        return process(db);
    }
public:
    Scheduler(){
        Database db;configure(db);
        db.exec("CREATE TABLE IF NOT EXISTS runs(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,params TEXT,status TEXT,detail TEXT DEFAULT '',result BLOB,code TEXT COLLATE NOCASE);"
            "CREATE TABLE IF NOT EXISTS products(source TEXT,product TEXT,bounds TEXT,image INTEGER REFERENCES images(id) ON DELETE CASCADE,PRIMARY KEY(source,product));"
            "CREATE TABLE IF NOT EXISTS samples(id INTEGER PRIMARY KEY AUTOINCREMENT,kind TEXT,meta TEXT,mask BLOB);"
            "CREATE TABLE IF NOT EXISTS building_cases(task INTEGER PRIMARY KEY REFERENCES tasks(id) ON DELETE CASCADE);"
            "CREATE TABLE IF NOT EXISTS projects(id INTEGER PRIMARY KEY AUTOINCREMENT,name TEXT NOT NULL,image INTEGER REFERENCES images(id) ON DELETE CASCADE,jobs TEXT NOT NULL);"
            "CREATE INDEX IF NOT EXISTS runs_queue ON runs(status,id)");
        db.exec("CREATE TABLE IF NOT EXISTS links(sample INTEGER REFERENCES samples(id) ON DELETE CASCADE,image INTEGER REFERENCES images(id) ON DELETE RESTRICT,PRIMARY KEY(sample,image))");
        bool hasCode=false;
        {
            Statement columns(db.db,"PRAGMA table_info(runs)");
            while(columns.step())hasCode|=columns.text(1)=="code";
        }
        if(!hasCode)db.exec("ALTER TABLE runs ADD COLUMN code TEXT COLLATE NOCASE");
        db.exec("CREATE UNIQUE INDEX IF NOT EXISTS run_number ON runs(code)");
        db.exec("UPDATE runs SET status='排队' WHERE status='运行中'");
    }
    Json submit(const Json& req){
        Database db;configure(db);
        Id image=req.at("image");
        string name=req.value("name","");
        db.exec("BEGIN IMMEDIATE");
        try{
            Statement q(db.db,"INSERT INTO tasks(id,image_id,state,requested_threshold,min_region) SELECT last_id+1,?,'queued','buildings',8 FROM catalog_ids WHERE kind='task'");
            q.bind(1,image);q.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            Statement linked(db.db,"INSERT INTO building_cases VALUES(?)");
            linked.bind(1,id);linked.step();
            Json jobs={{"建筑物提取",id}};
            if(!name.empty()){
                for(string kind:{"耕地提取","道路提取"}){
                    Statement run(db.db,"INSERT INTO runs(kind,params,status) VALUES(?,?,'排队')");
                    run.bind(1,kind);run.bind(2,Json::array({image}).dump());run.step();
                    Id runId=sqlite3_last_insert_rowid(db.db);
                    jobs[kind]=runId;
                    Statement input(db.db,"INSERT INTO run_inputs VALUES(?,?)");
                    input.bind(1,runId);input.bind(2,image);input.step();
                }
                Statement project(db.db,"INSERT INTO projects(name,image,jobs) VALUES(?,?,?)");
                project.bind(1,name);project.bind(2,image);project.bind(3,jobs.dump());project.step();
                id=sqlite3_last_insert_rowid(db.db);
            }
            db.exec("COMMIT");
            if(auto source=analysis::buildings.lock())source->kick();
            kick();
            return {{"id",id},{"jobs",jobs}};
        }catch(...){db.exec("ROLLBACK");throw;}
    }
    Id enqueue(const Json& data){
        string kind=data.at("kind");
        static set<string> supported={"下载","变化监测","道路提取","耕地提取","作物分类","作物估产"};
        if(!supported.count(kind)||!data.at("args").is_array())throw invalid_argument("无效任务");
        Database db;configure(db);
        db.exec("BEGIN IMMEDIATE");
        Statement q(db.db,"INSERT INTO runs(kind,params,status) VALUES(?,?,'排队')");
        q.bind(1,kind);q.bind(2,data.at("args").dump());q.step();
        Id id=sqlite3_last_insert_rowid(db.db);
        if(kind=="道路提取"||kind=="耕地提取"||kind=="变化监测"){
            const auto& inputs=data.at("args");
            if(inputs.size()!=(kind=="变化监测"?2:1))throw invalid_argument("输入影像数量不正确");
            for(auto& image:inputs){
                Statement link(db.db,"INSERT INTO run_inputs VALUES(?,?)");
                link.bind(1,id);link.bind(2,image.get<Id>());link.step();
            }
        }
        db.exec("COMMIT");
        kick();return id;
    }
};
Json featureSeries(const Json& meta){
    Database db;configure(db);
    map<int,double> values;
    Json geometry={{"type","GeometryCollection"},{"geometries",meta.at("geometry")}};
    for(auto& id:meta.at("ids")){
        auto image=Image::get(db,id);
        int y,m,d;
        if(sscanf_s(image.date.c_str(),"%d-%d-%d",&y,&m,&d)!=3||y!=meta.at("year")||m<1||m>12||d<1||d>31)
            throw invalid_argument("需要同年有效观测日期");
        int days[]={0,31,59,90,120,151,181,212,243,273,304,334};
        GeoRaster src(image.original);
        double index=src.medianIndex(geometry.dump(),meta.at("bands").at(0),meta.at("bands").at(1));
        if(isfinite(index))values[days[m-1]+d+(m>2&&y%4==0&&(y%100||y%400==0))]=index;
    }
    if(values.size()<3)throw invalid_argument("至少三个有效日期");
    Json out=Json::array();
    for(int j=0;j<6;j++){
        double date=values.begin()->first+(values.rbegin()->first-values.begin()->first)*j/5.;
        auto hi=values.lower_bound(int(ceil(date)));
        if(hi==values.begin())out.push_back(hi->second);
        else{
            auto lo=prev(hi);
            out.push_back(lo->second+(hi->second-lo->second)*(date-lo->first)/(hi->first-lo->first));
        }
    }
    return out;
}
}
void install(httplib::Server& server){
    auto scheduler=make_shared<Scheduler>();
    scheduler->kick();
    server.Post("/desk/labels",[](const httplib::Request& r,httplib::Response& res){
        try{
            Database db;configure(db);
            auto kind=r.form.get_field("kind");
            auto meta=Json::parse(r.form.get_field("meta"));
            auto ids=meta.at("ids").get<vector<Id>>();
            bool farm=kind=="作物分类"||kind=="作物估产";
            if(!farm&&kind!="变化监测"&&kind!="建筑物提取"&&kind!="耕地提取"&&kind!="道路提取")throw invalid_argument("未知任务");
            if(ids.empty()||ids.size()>512||set<Id>(ids.begin(),ids.end()).size()!=ids.size()||
               meta.at("source").get<string>().find_first_not_of(" \t\n")==string::npos||
               meta.at("version").get<string>().find_first_not_of(" \t\n")==string::npos)throw invalid_argument("请检查影像、来源与版本");
            string mask;
            cv::Mat label;
            if(farm){
                if(meta.at("season").empty()||(kind=="作物估产"&&meta.at("crop").empty()))throw invalid_argument("请填写季次与作物");
                if(meta.contains("useLibrary")&&meta.at("useLibrary")==true)
                    meta["geometry"]=::registeredPlot(meta.at("plot").get<Id>());
                if(meta.at("bands").at(0)==meta.at("bands").at(1))throw invalid_argument("红光与近红外不能使用同一波段");
                if(kind=="作物估产"){
                    const map<string,double> factors={{"kg/ha",1},{"吨/公顷",1000},{"公斤/亩",15}};
                    const auto factor=factors.at(meta.at("unit").get<string>());
                    meta["label"]=nullptr;
                    if(!meta.at("raw").is_null()){
                        const double value=meta.at("raw").get<double>()*factor;
                        if(!isfinite(value)||value<0)throw invalid_argument("实测单产无效");
                        meta["label"]=value;
                    }
                }else meta["label"]=meta.at("crop");
                meta["series"]=featureSeries(meta);
            }else{
                if(ids.size()!=(kind=="变化监测"?2:1)||!r.form.has_file("mask"))throw invalid_argument("检查影像数量和标签");
                mask=r.form.get_file("mask").content;
                label=cv::imdecode(vector<uchar>(mask.begin(),mask.end()),cv::IMREAD_GRAYSCALE);
                if(label.empty()||cv::countNonZero((label!=0)&(label!=255)))throw invalid_argument("需要黑白二值标签");
            }
            db.exec("BEGIN IMMEDIATE");
            meta["dates"]=Json::array();
            for(auto id:ids){
                auto image=Image::get(db,id);
                if(!farm&&ImageEngine::decode(image.preview).size()!=label.size())throw invalid_argument("尺寸不匹配");
                meta["dates"].push_back(image.date);
            }
            if(kind=="变化监测"&&(meta["dates"][0]==""||meta["dates"][0]>=meta["dates"][1]))throw invalid_argument("需要前后两个日期");
            Statement add(db.db,"INSERT INTO samples(kind,meta,mask) VALUES(?,?,?)");
            add.bind(1,kind);add.bind(2,meta.dump());if(!mask.empty())add.blob(3,mask);add.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            for(auto image:ids){
                Statement link(db.db,"INSERT INTO links(sample,image) VALUES(?,?)");
                link.bind(1,id);link.bind(2,image);link.step();
            }
            db.exec("COMMIT");
            res.set_content(Json{{"id",id}}.dump(),"application/json");
        }catch(const exception& e){res.status=400;res.set_content(Json{{"error",e.what()}}.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");}
    });
    server.Delete(R"(/desk/labels/([0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        Database db;configure(db);Statement del(db.db,"DELETE FROM samples WHERE id=?");
        del.bind(1,stoll(r.matches[1].str()));del.step();res.status=204;
    });
    server.Post("/api/native/([a-z]+)",[scheduler](const httplib::Request& r,httplib::Response& response){
        try{
            string op=r.matches[1].str();
            Json result;
            if(op=="grade"){
                auto cuts=Json::parse(r.get_param_value("cuts")).get<array<double,3>>();
                array<int,4> counts{};
                auto bytes=MathematicalAnalysis::grade(r.body,cuts,counts);
                response.set_header("X-Counts",Json(counts).dump());
                response.set_content(bytes,"application/octet-stream");return;
            }
            if(op=="road"||op=="regions"||op=="clean"||op=="intersection"||op=="quality"){
                auto img=ImageEngine::decode(r.body);
                if(op=="road"){
                    auto mask=ImageEngine::segment(Model::Road,img);
                    response.set_content(ImageEngine::png(mask),"image/png");return;
                }
                cv::Mat a,b;
                cv::extractChannel(img,a,2);cv::extractChannel(img,b,1);
                a=a>0;b=b>0;
                if(op=="quality"){
                    int tp=cv::countNonZero(a&b),pred=cv::countNonZero(a),actual=cv::countNonZero(b);
                    result={{"IoU",survey::ratio(tp,pred+actual-tp)},{"Precision",survey::ratio(tp,pred)},
                            {"Recall",survey::ratio(tp,actual)}};
                }else if(op=="regions")result=MathematicalAnalysis::components(a);
                else{
                    cv::Mat mask;
                    if(op=="clean"){
                        int radius=stoi(r.get_param_value("radius")),minimum=stoi(r.get_param_value("minimum"));
                        if(radius<0||radius>8||minimum<1||minimum>100000)throw invalid_argument("无效修整参数");
                        mask=ImageEngine::clean(a,radius,minimum);
                    }else mask=a&b;
                    response.set_content(ImageEngine::png(mask),"image/png");return;
                }
            }else if(op=="geo"){
                GeoRaster geo(r.body);
                result={{"width",geo.size.width},{"height",geo.size.height},{"bands",geo.bands},
                        {"transform",geo.affine},{"crs",geo.crs},{"pixel_m2",geo.pixelArea()},
                        {"valid",cv::countNonZero(geo.valid())}};
            }else{
                auto input=Json::parse(r.body);
                if(op=="pair"){
                    Database db;configure(db);
                    GeoRaster grid(Image::get(db,input.at("grid")).original);
                    GeoRaster source(Image::get(db,input.at("source")).original);
                    response.set_content(grid.alignedTiff(source),"image/tiff");return;
                }else if(op=="rename"||op=="delete"||op=="unproject"){
                    Database db;configure(db);
                    Id id=input.at("id");
                    if(op=="rename"){
                        string code=input.at("code");
                        if(code.empty()||code.size()>192||code.find_first_not_of(" \t\r\n")==string::npos||
                           ((code[0]=='S'||code[0]=='s')&&code.size()>1&&code.find_first_not_of("0123456789",1)==string::npos))
                            throw invalid_argument("编号为空、过长或为系统保留");
                        Statement q(db.db,"UPDATE OR IGNORE runs SET code=? WHERE id=?");
                        q.bind(1,code);q.bind(2,id);q.step();
                    }else{
                        Statement q(db.db,op=="delete"?"DELETE FROM runs WHERE id=? AND status IN ('完成','失败')":
                                   "DELETE FROM projects WHERE id=?");
                        q.bind(1,id);q.step();
                    }
                    if(!sqlite3_changes(db.db))throw invalid_argument("编号重复、记录不存在或任务仍在运行");
                    result={{"id",id}};
                }else if(op=="submit")result=scheduler->submit(input);
                else if(op=="enqueue")result={{"id",scheduler->enqueue(input)}};
                else if(op=="indices")result=BatchInput(input).indices(input);
                else if(op=="winnipeg")result=BatchInput(input).classify();
                else if(op=="archive"){
                    if(!input.is_array()||input.empty()||input.size()>2)throw invalid_argument("归档条数无效");
                    Database db;configure(db);
                    db.exec("BEGIN IMMEDIATE");
                    for(auto& item:input){
                        string kind=item.at("kind");
                        static const set<string> kinds={"作物分类","作物估产","大麦跨年估产","公开分类实验","小麦估产验证","自有影像分类","自有影像估产"};
                        if(!kinds.count(kind))throw invalid_argument("归档类型无效");
                        Statement q(db.db,"INSERT INTO runs(kind,params,status,detail) VALUES(?,?,'完成',?)");
                        q.bind(1,kind);q.bind(2,item.at("source").get<string>());q.bind(3,item.at("detail").dump());q.step();
                        result.push_back(sqlite3_last_insert_rowid(db.db));
                    }
                    db.exec("COMMIT");
                }
                else if(op=="ols")result=MathematicalAnalysis::ols(input);
                else if(op=="weekly")result=MathematicalAnalysis::weekly(input);
                else if(op=="fit")result=MathematicalAnalysis::fit(input);
                else if(op=="errors")result=MathematicalAnalysis::errors(input);
                else if(op=="jobs")result=JobCatalog().list();
                else if(op=="training")result=FarmStudy::training();
                else if(op=="series")result=Season::assemble(input);
                else if(op=="features")result=featureSeries(input);
                else throw invalid_argument("未知请求");
            }
            response.set_content(result.dump(),"application/json");
        }catch(const exception& ex){
            response.status=400;
            response.set_content(Json{{"error",ex.what()}}.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
        }
    });
}
}
void register_analysis(httplib::Server& server){remote::install(server);}
