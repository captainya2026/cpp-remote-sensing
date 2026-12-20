#include "../core/performance.hpp"
#include "../engine/classification_metrics.hpp"
#include "../engine/analysis_strategy.hpp"
#include "../database/repositories.hpp"
#include "../algorithms/farm_study.hpp"
#include <opencv2/imgcodecs.hpp>
#include "../core/worker_pool.hpp"
#define NOMINMAX
#include "../database/database.hpp"
#include "../engine/image_engine.hpp"
#include "../gis/geodata.hpp"
#include "../engine/batch_input.hpp"
#include "../engine/mask_analysis.hpp"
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
        ifstream in(app::root/"config"/"teaching.json");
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
        string content;
        for(const auto& entry:config.at("samples").items()){
            if(entry.value().at("area")!=area||entry.value().at("date")!=date)continue;
            auto file=app::root/"datasets"/"public_samples"/(entry.key()+".tif");
            ifstream cache(file,ios::binary);
            if(cache)content.assign(istreambuf_iterator<char>(cache),istreambuf_iterator<char>());
            break;
        }
        if(content.empty())content=fetch("/api/data/v1/item/bbox/"+bounds+"/"+size+".tif?collection=naip&item="+scene+"&assets=image");
        GeoRaster raster(content);
        if(!raster.referenced||raster.bands<4||!cv::countNonZero(raster.valid()))throw runtime_error("无有效覆盖");
        auto png=ImageEngine::png(raster.rgb());
        Transaction tx(db);
        {
            if(auto id=existing()){tx.commit();return id;}
            Statement s(db.db,"INSERT INTO images(id,name,area,captured,original,preview) SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'");
            s.bind(1,"NAIP "+area+" "+date);s.bind(2,area);s.bind(3,date);s.blob(4,content);s.blob(5,png);s.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            Statement p(db.db,"INSERT INTO products(source,product,bounds,image) VALUES('NAIP',?,?,?)");
            p.bind(1,product);p.bind(2,bounds);p.bind(3,id);p.step();
            tx.commit();
            return id;
        }
    }
};

class SurveyTasks {
    TeachingSource source;
public:
    AnalysisOutput execute(Database& db,const string& kind,const Json& args){
        if(kind=="下载")return {{{"入库影像",source.download(db,args.at(0),args.at(1))}},{}};
        return AnalysisStrategy::forCase(kind).run({&db,args});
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
    Json list(const Json& filter){
        auto type=filter.value("kind",""),status=filter.value("status","");
        auto needle=filter.value("query","");
        auto fold=[](std::string s){
            for(char& c:s)if(c>='A'&&c<='Z')c+='a'-'A';
            return s;
        };
        needle=fold(needle);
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
        if(type.empty()&&status.empty()&&needle.empty())return rows;
        Json selected=Json::array();
        for(const auto& row:rows){
            if((!type.empty()&&row[3]!=type)||(!status.empty()&&row[5]!=status))continue;
            auto text=row[2].get<string>()+" "+row[4].get<string>();
            if(fold(text).find(needle)!=string::npos)selected.push_back(row);
        }
        return selected;
    }
    Json layers(){
        Statement names(db.db,"SELECT id,name FROM images");
        while(names.step())images.emplace(names.number(0),names.text(1));
        Statement query(db.db,R"sql(
          SELECT '建筑物提取',id,json_array(image_id) FROM tasks
          WHERE requested_threshold='buildings' AND state='completed' AND length(result)>0
          UNION ALL
          SELECT kind,id,params FROM runs
          WHERE kind IN ('道路提取','耕地提取','变化监测') AND status='完成' AND length(result)>0
          ORDER BY 2 DESC
        )sql");
        Json out=Json::array();
        while(query.step()){
            auto ids=Json::parse(query.text(2),nullptr,false);
            if(!ids.is_array()||ids.size()!=(query.text(0)=="变化监测"?2:1))continue;
            if(!std::all_of(ids.begin(),ids.end(),[&](const Json& id){
                return id.is_number_integer()&&images.count(id.get<Id>());
            }))continue;
            out.push_back({query.text(0),query.number(1),describe(query.text(0),query.text(2))});
        }
        return out;
    }
    Json projects(){
        Json out=Json::array();
        Statement query(db.db,"SELECT id,name,image,jobs FROM projects ORDER BY id DESC");
        while(query.step())out.push_back({{"id",query.number(0)},{"name",query.text(1)},
                                         {"image",query.number(2)},{"jobs",query.text(3)}});
        return out;
    }
    Json latest(const std::string& kind){
        bool building=kind=="建筑物提取";
        Statement q(db.db,building?
            "SELECT id,state FROM tasks WHERE requested_threshold='buildings' ORDER BY id DESC":
            "SELECT id,status FROM runs WHERE kind=? ORDER BY id DESC");
        if(!building)q.bind(1,kind);
        Json result=nullptr;
        while(q.step()){
            if(result.is_null())result={{"id",q.number(0)},{"status",q.text(1)},{"success",nullptr}};
            if(q.text(1)=="completed"||q.text(1)=="完成"){
                result["success"]=q.number(0);
                break;
            }
        }
        return result;
    }
    static Json performance(){
        auto load=analysis::pool().load();
        Database conn;
        Statement counts(conn.db,"SELECT (SELECT count(*) FROM runs WHERE status='排队')+"
            "(SELECT count(*) FROM tasks WHERE state='queued'),"
            "(SELECT count(*) FROM runs WHERE status='运行中')+(SELECT count(*) FROM tasks WHERE state='running')");
        counts.step();
        return {{"workers",load.threads},{"active",load.active},{"pending",load.queued},
            {"queued",counts.number(0)},{"running",counts.number(1)},{"rows",analysis::performance().snapshot()}};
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
        analysis::Timer timer;
        string detail,blob,status="完成";
        try{
            auto output=tasks.execute(db,kind,Json::parse(params));
            detail=output.detail.dump();
            blob=std::move(output.png);
        }catch(const exception& ex){
            status="失败";
            detail=Json{{"失败原因",ex.what()}}.dump(-1,' ',false,Json::error_handler_t::replace);
        }
        analysis::performance().record(kind,timer.elapsed(),status=="完成");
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
            "CREATE INDEX IF NOT EXISTS sample_kind ON samples(kind,id);CREATE INDEX IF NOT EXISTS runs_queue ON runs(status,id)");
        db.exec("CREATE TABLE IF NOT EXISTS links(sample INTEGER REFERENCES samples(id) ON DELETE CASCADE,image INTEGER REFERENCES images(id) ON DELETE RESTRICT,PRIMARY KEY(sample,image))");
        db.exec("CREATE INDEX IF NOT EXISTS links_image ON links(image)");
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
        Transaction tx(db);
        {
            Statement q(db.db,"INSERT INTO tasks(id,image_id,state,requested_threshold,min_region) SELECT last_id+1,?,'queued','buildings',8 FROM catalog_ids WHERE kind='task'");
            q.bind(1,image);q.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            Statement linked(db.db,"INSERT INTO building_cases VALUES(?)");
            linked.bind(1,id);linked.step();
            Json jobs={{"建筑物提取",id}};
            if(!name.empty()){
                for(string kind:{"耕地提取","道路提取"}){
                    jobs[kind]=RunRepository::enqueue(db,kind,Json::array({image}),true);
                }
                Statement project(db.db,"INSERT INTO projects(name,image,jobs) VALUES(?,?,?)");
                project.bind(1,name);project.bind(2,image);project.bind(3,jobs.dump());project.step();
                id=sqlite3_last_insert_rowid(db.db);
            }
            tx.commit();
            if(auto source=analysis::buildings.lock())source->kick();
            kick();
            return {{"id",id},{"jobs",jobs}};
        }
    }
    Id enqueue(const Json& data){
        string kind=data.at("kind");
        static set<string> supported={"下载","变化监测","道路提取","耕地提取","作物分类","作物估产"};
        if(!supported.count(kind)||!data.at("args").is_array())throw invalid_argument("无效任务");
        Database db;configure(db);
        Transaction tx(db);
        bool images=kind=="道路提取"||kind=="耕地提取"||kind=="变化监测";
        const auto& args=data.at("args");
        if(args.size()!=((kind=="变化监测"||kind=="下载")?2:1))throw invalid_argument("输入数量不正确");
        Id id=RunRepository::enqueue(db,kind,args,images);
        tx.commit();
        kick();return id;
    }
};
Json featureSeries(const Json& meta){
    Database db;configure(db);
    map<int,double> values;
    Json geometry={{"type","GeometryCollection"},{"geometries",meta.at("geometry")}};
    for(auto& id:meta.at("ids")){
        auto image=ImageRepository::get(db,id);
        int y,m,d;
        if(sscanf_s(image.date().c_str(),"%d-%d-%d",&y,&m,&d)!=3||y!=meta.at("year")||m<1||m>12||d<1||d>31)
            throw invalid_argument("需要同年有效观测日期");
        int days[]={0,31,59,90,120,151,181,212,243,273,304,334};
        const auto& src=image.raster();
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
            Transaction tx(db);
            meta["dates"]=Json::array();
            for(auto id:ids){
                auto image=ImageRepository::get(db,id);
                if(!farm&&image.pixels().size()!=label.size())throw invalid_argument("尺寸不匹配");
                meta["dates"].push_back(image.date());
            }
            if(kind=="变化监测"&&(meta["dates"][0]==""||meta["dates"][0]>=meta["dates"][1]))throw invalid_argument("需要前后两个日期");
            Statement add(db.db,"INSERT INTO samples(kind,meta,mask) VALUES(?,?,?)");
            add.bind(1,kind);add.bind(2,meta.dump());if(!mask.empty())add.blob(3,mask);add.step();
            Id id=sqlite3_last_insert_rowid(db.db);
            for(auto image:ids){
                Statement link(db.db,"INSERT INTO links(sample,image) VALUES(?,?)");
                link.bind(1,id);link.bind(2,image);link.step();
            }
            tx.commit();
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
                    auto gridImage=ImageRepository::get(db,input.at("grid")); const auto& grid=gridImage.raster();
                    auto sourceImage=ImageRepository::get(db,input.at("source")); const auto& source=sourceImage.raster();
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
                    Transaction tx(db);
                    for(auto& item:input){
                        string kind=item.at("kind");
                        static const set<string> kinds={"作物分类","作物估产","大麦跨年估产","公开分类实验","小麦估产验证","自有影像分类","自有影像估产"};
                        if(!kinds.count(kind))throw invalid_argument("归档类型无效");
                        Statement q(db.db,"INSERT INTO runs(kind,params,status,detail) VALUES(?,?,'完成',?)");
                        q.bind(1,kind);q.bind(2,item.at("source").get<string>());q.bind(3,item.at("detail").dump());q.step();
                        result.push_back(sqlite3_last_insert_rowid(db.db));
                    }
                    tx.commit();
                }
                else if(op=="barley")result=MathematicalAnalysis::barley(input);
                else if(op=="ols")result=MathematicalAnalysis::ols(input);
                else if(op=="weekly")result=MathematicalAnalysis::weekly(input);
                else if(op=="classification")result=audit::classification(input);
                else if(op=="fit"){
                    analysis::Timer timer;
                    try{
                        result=MathematicalAnalysis::fit(input);
                    }catch(...){
                        analysis::performance().record("地块模型拟合",timer.elapsed(),false);
                        throw;
                    }
                    analysis::performance().record("地块模型拟合",timer.elapsed(),true);
                }
                else if(op=="errors")result=MathematicalAnalysis::errors(input);
                else if(op=="jobs")result=JobCatalog().list(input);
                else if(op=="layers")result=JobCatalog().layers();
                else if(op=="projects")result=JobCatalog().projects();
                else if(op=="latest")result=JobCatalog().latest(input.at("kind"));
                else if(op=="performance")result=JobCatalog::performance();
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
