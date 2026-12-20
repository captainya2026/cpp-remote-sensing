#pragma once
#include "database.hpp"
#include "../gis/geodata.hpp"
#include <json.hpp>
#include <mutex>
#include <cmath>
namespace remote {
using Json=nlohmann::json;
class SpatialCatalog {
    Database db;
    static inline std::mutex indexing;
public:
    SpatialCatalog(){db.exec("PRAGMA busy_timeout=15000;PRAGMA foreign_keys=ON;");}
    void migrate(){
        db.exec(R"sql(
        BEGIN IMMEDIATE;
        CREATE TABLE IF NOT EXISTS app_migrations(version INTEGER PRIMARY KEY,applied TEXT DEFAULT CURRENT_TIMESTAMP);
        CREATE VIRTUAL TABLE IF NOT EXISTS footprints USING rtree(image,west,east,south,north);
        CREATE TABLE IF NOT EXISTS raster_info(image INTEGER PRIMARY KEY REFERENCES images(id) ON DELETE CASCADE,
            width INTEGER,height INTEGER,bands INTEGER,bounds TEXT,note TEXT);
        CREATE INDEX IF NOT EXISTS images_area_date ON images(area,captured);
        CREATE INDEX IF NOT EXISTS images_date ON images(captured);
        CREATE INDEX IF NOT EXISTS queue_state ON tasks(state,id);
        CREATE INDEX IF NOT EXISTS runs_history ON runs(kind,id DESC);
        CREATE INDEX IF NOT EXISTS sample_kind ON samples(kind,id);
        CREATE INDEX IF NOT EXISTS image_links ON links(image);
        CREATE TABLE IF NOT EXISTS job_events(id INTEGER PRIMARY KEY,source TEXT,job INTEGER,state TEXT,at TEXT DEFAULT CURRENT_TIMESTAMP);
        CREATE INDEX IF NOT EXISTS event_history ON job_events(source,job,id);
        CREATE TRIGGER IF NOT EXISTS geo_delete AFTER DELETE ON images BEGIN
            DELETE FROM footprints WHERE image=old.id;
            DELETE FROM raster_info WHERE image=old.id;
        END;
        CREATE TRIGGER IF NOT EXISTS geo_change AFTER UPDATE OF original ON images BEGIN
            DELETE FROM footprints WHERE image=old.id;
            DELETE FROM raster_info WHERE image=old.id;
        END;
        CREATE TRIGGER IF NOT EXISTS record_case AFTER INSERT ON runs BEGIN
            INSERT INTO job_events(source,job,state) VALUES('S',new.id,new.status);
        END;
        CREATE TRIGGER IF NOT EXISTS update_case AFTER UPDATE OF status ON runs WHEN new.status<>old.status BEGIN
            INSERT INTO job_events(source,job,state) VALUES('S',new.id,new.status);
        END;
        CREATE TRIGGER IF NOT EXISTS record_build AFTER INSERT ON tasks BEGIN
            INSERT INTO job_events(source,job,state) VALUES('B',new.id,new.state);
        END;
        CREATE TRIGGER IF NOT EXISTS update_build AFTER UPDATE OF state ON tasks WHEN new.state<>old.state BEGIN
            INSERT INTO job_events(source,job,state) VALUES('B',new.id,new.state);
        END;
        CREATE TABLE IF NOT EXISTS run_inputs(
            run INTEGER REFERENCES runs(id) ON DELETE CASCADE,
            image INTEGER REFERENCES images(id) ON DELETE RESTRICT,
            PRIMARY KEY(run,image));
        CREATE INDEX IF NOT EXISTS by_input ON run_inputs(image,run);
        INSERT OR IGNORE INTO app_migrations(version) VALUES(1);
        COMMIT;
        )sql");
        Statement version(db.db,"SELECT 1 FROM app_migrations WHERE version=2");
        if(!version.step()){
            db.exec("BEGIN IMMEDIATE");
            Statement old(db.db,"SELECT id,params FROM runs WHERE kind IN ('道路提取','耕地提取','变化监测')");
            while(old.step()){
                auto ids=Json::parse(old.text(1),nullptr,false);
                if(!ids.is_array())continue;
                for(auto& id:ids)if(id.is_number_integer()){
                    Statement insert(db.db,"INSERT OR IGNORE INTO run_inputs SELECT ?,id FROM images WHERE id=?");
                    insert.bind(1,old.number(0));insert.bind(2,id.get<Id>());insert.step();
                }
            }
            db.exec("INSERT OR IGNORE INTO app_migrations(version) VALUES(2);COMMIT");
        }
    }
    void refresh(){
        std::lock_guard<std::mutex> guard(indexing);
        std::vector<Id> ids;
        Statement list(db.db,"SELECT id FROM images LEFT JOIN raster_info ON image=id WHERE image IS NULL");
        while(list.step())ids.push_back(list.number(0));
        for(Id id:ids){
            std::string raw,note,bounds;
            int w=0,h=0,n=0;
            {Statement get(db.db,"SELECT original FROM images WHERE id=?");get.bind(1,id);
             if(!get.step())continue;raw=get.bytes(0);}
            std::array<double,4> box{};
            try{
                GeoRaster raster(std::move(raw));
                w=raster.size.width;h=raster.size.height;n=raster.bands;
                if(raster.referenced){box=raster.extent();bounds=Json(box).dump();}
                else note="无地理坐标";
            }catch(const std::exception&){note="空间信息不可用";}
            db.exec("BEGIN IMMEDIATE");
            Statement meta(db.db,"INSERT OR IGNORE INTO raster_info SELECT id,?,?,?,?,? FROM images WHERE id=?");
            meta.bind(1,w);meta.bind(2,h);meta.bind(3,n);meta.bind(4,bounds);meta.bind(5,note);meta.bind(6,id);meta.step();
            if(sqlite3_changes(db.db)&&!bounds.empty()){
                Statement add(db.db,"INSERT OR REPLACE INTO footprints VALUES(?,?,?,?,?)");
                add.bind(1,id);
                int pos=2;for(auto j:{0,2,1,3})add.bind(pos++,Json(box[j]).dump());
                add.step();
            }
            db.exec("COMMIT");
        }
    }
    Json search(const Json& req){
        refresh();
        std::string sql="SELECT id,name,captured,area,width,height,bands,bounds,note FROM images JOIN raster_info r ON r.image=id ";
        bool filter=req.contains("bbox");
        std::array<double,4> box{};
        if(filter){
            if(req.at("bbox").size()!=4)throw std::invalid_argument("需要西、南、东、北四个值");
            box=req.at("bbox").get<std::array<double,4>>();
            if(box[0]<-180||box[1]<-90||box[2]>180||box[3]>90||box[0]>=box[2]||box[1]>=box[3])
                throw std::invalid_argument("范围无效，请使用西、南、东、北顺序");
            sql+="JOIN footprints f ON f.image=id WHERE east>=? AND north>=? AND west<=? AND south<=? ";
        }
        Statement q(db.db,(sql+"ORDER BY id DESC").c_str());
        if(filter)for(int i=0;i<4;i++)q.bind(i+1,Json(box[i]).dump());
        Json rows=Json::array();
        while(q.step())rows.push_back({{"id",q.number(0)},{"name",q.text(1)},{"date",q.text(2)},{"area",q.text(3)},
            {"width",q.number(4)},{"height",q.number(5)},{"bands",q.number(6)},{"extent",q.text(7)},{"note",q.text(8)}});
        return rows;
    }
    Json inspect(){
        Statement check(db.db,"PRAGMA quick_check");
        check.step();
        Statement foreign(db.db,"PRAGMA foreign_key_check");
        int broken=0;while(foreign.step())++broken;
        Statement query(db.db,"SELECT (SELECT COUNT(*) FROM images),(SELECT COUNT(*) FROM footprints),(SELECT COUNT(*) FROM runs)+(SELECT COUNT(*) FROM tasks),(SELECT COUNT(*) FROM samples)");
        query.step();
        Json events=Json::array();
        Statement logs(db.db,"SELECT source,job,state,at FROM job_events ORDER BY id DESC LIMIT 30");
        while(logs.step())events.push_back({logs.text(0)+std::to_string(logs.number(1)),logs.text(2),logs.text(3)});
        return {{"check",check.text(0)},{"foreign",broken},{"images",query.number(0)},{"indexed",query.number(1)},
                {"tasks",query.number(2)},{"samples",query.number(3)},{"events",events}};
    }
    Json backup(){
        auto dir=app::data()/"backups";
        std::filesystem::create_directories(dir);
        auto name="catalog-"+std::to_string(std::chrono::system_clock::now().time_since_epoch().count())+".sqlite3";
        Statement copy(db.db,"VACUUM INTO ?");
        copy.bind(1,(dir/name).u8string());copy.step();
        return {{"file","data/backups/"+name}};
    }
};
}
