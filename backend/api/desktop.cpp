#include "../algorithms/season.hpp"
#include "../database/spatial_catalog.hpp"
#include "../algorithms/farm_study.hpp"
#include "../engine/image_engine.hpp"
#include <httplib.h>
namespace remote {
class DemoLibrary {
public:
    static Id import(const std::string& key){
        struct Sample{const char* area;const char* date;};
        static const std::map<std::string,Sample> allowed={
            {"mixed",{"Ames 城乡交界","2021-08-18"}},{"soy",{"CDL Soy","2021-08-18"}},
            {"before",{"Ames A","2021-08-18"}},{"after",{"Ames A","2023-09-02"}}};
        auto s=allowed.at(key);
        Json config;
        std::ifstream(app::root/"config"/"teaching.json")>>config;
        std::string product=config.at("products").at(s.date).get<std::string>()+"-"+s.area;
        Database db;
        db.exec("PRAGMA foreign_keys=ON;PRAGMA busy_timeout=15000;BEGIN IMMEDIATE");
        Statement current(db.db,"SELECT image FROM products WHERE source='NAIP' AND product=?");
        current.bind(1,product);
        if(current.step()){Id id=current.number(0);db.exec("COMMIT");return id;}
        auto path=app::root/(app::portable?"samples":"datasets/public_samples")/(key+".tif");
        std::ifstream in(path,std::ios::binary);
        if(!in)throw std::runtime_error("本地缺少教学影像，请使用自有影像");
        std::string raw((std::istreambuf_iterator<char>(in)),{});
        GeoRaster raster(raw);
        auto png=ImageEngine::png(raster.rgb());
        Statement add(db.db,"INSERT INTO images(id,name,area,captured,original,preview) SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'");
        add.bind(1,std::string("NAIP ")+s.area+" "+s.date);add.bind(2,s.area);add.bind(3,s.date);
        add.blob(4,raw);add.blob(5,png);add.step();
        Id id=sqlite3_last_insert_rowid(db.db);
        Statement meta(db.db,"INSERT INTO products(source,product,bounds,image) VALUES('NAIP',?,?,?)");
        meta.bind(1,product);meta.bind(2,config.at("areas").at(s.area).get<std::string>());meta.bind(3,id);meta.step();
        db.exec("COMMIT");return id;
    }
};
Json history(){
    Database db;
    db.exec("PRAGMA busy_timeout=10000");
    Json rows=Json::array();
    Statement q(db.db,R"sql(
      SELECT 'B',t.id,'建筑物提取',t.image_id,t.state,t.error,t.white,t.total,t.regions,t.code
        FROM tasks t WHERE requested_threshold='buildings'
      UNION ALL
      SELECT 'S',id,kind,params,status,detail,0,0,0,code FROM runs
        WHERE kind IN ('道路提取','耕地提取','变化监测','作物分类','作物估产')
      ORDER BY 2 DESC
    )sql");
    while(q.step()){
        auto building=q.text(0)=="B";
        Json info;
        if(building)info={{"建筑像素",q.number(6)},{"总像素",q.number(7)},{"斑块数",q.number(8)},{"失败原因",q.text(5)}};
        else if(!q.text(5).empty())info=Json::parse(q.text(5),nullptr,false);
        auto ids=building?Json::array({q.number(3)}):Json::parse(q.text(3),nullptr,false);
        if(ids.is_discarded()||!ids.is_array()||ids.empty())continue;
        rows.push_back({{"key",q.text(0)+std::to_string(q.number(1))},{"type",q.text(2)},{"image",ids.at(0)},
             {"ids",ids},{"status",q.text(4)},{"info",info.is_discarded()?Json(nullptr):info},{"code",q.text(9)}});
    }
    return rows;
}
}
void register_reports(httplib::Server&);
void register_tools(httplib::Server&);
void register_desktop(httplib::Server& server){
    using namespace remote;
    SpatialCatalog().migrate();
    register_reports(server);
    register_tools(server);
    server.Get(R"(/desk/preview/(mixed|soy|before|after))",[](const httplib::Request& r,httplib::Response& res){
        auto path=app::root/(app::portable?"samples":"datasets/public_samples")/(r.matches[1].str()+".tif");
        std::ifstream in(path,std::ios::binary);
        if(!in){res.status=404;return;}
        std::string raw((std::istreambuf_iterator<char>(in)),{});
        GeoRaster geo(std::move(raw));
        res.set_content(ImageEngine::png(geo.rgb()),"image/png");
    });
    server.Get(R"(/desk/labels/([0-9]{1,18})/mask)",[](const httplib::Request& r,httplib::Response& res){
        Database db;
        Statement q(db.db,"SELECT mask FROM samples WHERE id=?");
        q.bind(1,std::stoll(r.matches[1].str()));
        if(!q.step()||q.bytes(0).empty()){res.status=404;return;}
        res.set_content(q.bytes(0),"image/png");
    });
    server.Get("/desk/labels",[](const httplib::Request&,httplib::Response& res){
        Database db;
        Statement q(db.db,"SELECT id,kind,meta FROM samples ORDER BY id DESC");
        Json list=Json::array();
        while(q.step()){
            auto m=Json::parse(q.text(2),nullptr,false);
            if(!m.is_object()||!m["ids"].is_array())continue;
            list.push_back({{"id",q.number(0)},{"kind",q.text(1)},{"ids",m["ids"]},
                            {"dates",m["dates"]},{"plot",m["plot"]},{"year",m["year"]},{"season",m["season"]},{"crop",m["crop"]},
                            {"label",m["label"]},{"source",m["source"]},{"version",m["version"]}});
        }
        res.set_content(list.dump(),"application/json");
    });
    server.Post("/desk/([a-z]+)",[](const httplib::Request& r,httplib::Response& res){
        try{
            auto op=r.matches[1].str();
            Json out;
            if(op=="observe"){
                auto geo=Season::boundaries(Json::parse(r.form.get_field("geo")));
                GeoRaster raster(r.form.get_file("image").content);
                out=Season::extract(raster,geo,std::stoi(r.form.get_field("red")),std::stoi(r.form.get_field("nir")));
            }else if(op=="season"){
                auto data=Season::assemble(Json::parse(r.body));
                out=FarmStudy::predict(data.at("plots"),false);
                out["dates"]=data["dates"];
            }else if(op=="farm")out=FarmStudy::run(r.body);
            else if(op=="search")out=SpatialCatalog().search(Json::parse(r.body));
            else if(op=="check")out=SpatialCatalog().inspect();
            else if(op=="backup")out=SpatialCatalog().backup();
            else if(op=="history")out=history();
            else if(op=="sample")out={{"id",DemoLibrary::import(r.body)}};
            else throw std::invalid_argument("未知请求");
            res.set_content(out.dump(),"application/json");
        }catch(const std::exception& e){
            res.status=400;res.set_content(Json{{"error",e.what()}}.dump(-1,' ',false,Json::error_handler_t::replace),"application/json");
        }
    });
    server.Get(R"(/desk/result/([BS])([0-9]{1,18}))",[](const httplib::Request& r,httplib::Response& res){
        Database db;
        Statement q(db.db,r.matches[1].str()=="B"?"SELECT result FROM tasks WHERE id=?":"SELECT result FROM runs WHERE id=?");
        q.bind(1,std::stoll(r.matches[2].str()));
        if(!q.step()||q.bytes(0).empty()){res.status=404;return;}
        res.set_content(q.bytes(0),"image/png");
    });
}
