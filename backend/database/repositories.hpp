#pragma once
#include "database.hpp"
#include "../engine/remote_image.hpp"
#include <map>
#include <json.hpp>
namespace remote {
class ImageRepository {
public:
    static RemoteImage get(Database& db,Id id){
        Statement s(db.db,"SELECT captured,original,preview FROM images WHERE id=?");
        s.bind(1,id);
        if(!s.step())throw std::invalid_argument("输入影像不存在");
        return {s.text(0),s.bytes(1),s.bytes(2)};
    }
    static bool remove(Database& db,Id id){
        Transaction transaction(db);
        Statement used(db.db,"SELECT 1 FROM run_inputs j JOIN runs r ON r.id=j.run WHERE j.image=? AND r.status IN ('排队','运行中') UNION ALL SELECT 1 FROM links WHERE image=?");
        used.bind(1,id);
        used.bind(2,id);
        if(used.step())return false;
        for(auto sql:{"DELETE FROM runs WHERE id IN (SELECT run FROM run_inputs WHERE image=?)",
                      "DELETE FROM tasks WHERE image_id=?","DELETE FROM images WHERE id=?"}){
            Statement drop(db.db,sql);
            drop.bind(1,id);
            drop.step();
        }
        transaction.commit();
        return true;
    }
};
class SampleRepository {
public:
    static std::map<Id,nlohmann::json> byKind(Database& db,const std::string& kind){
        std::map<Id,nlohmann::json> rows;
        Statement q(db.db,"SELECT id,meta FROM samples WHERE kind=? ORDER BY id");
        q.bind(1,kind);
        while(q.step())rows.emplace(q.number(0),nlohmann::json::parse(q.text(1)));
        return rows;
    }
};
class RunRepository {
public:
    static Id enqueue(Database& db,const std::string& kind,const nlohmann::json& args,bool images){
        Statement q(db.db,"INSERT INTO runs(kind,params,status) VALUES(?,?,'排队')");
        q.bind(1,kind);
        q.bind(2,args.dump());
        q.step();
        Id id=sqlite3_last_insert_rowid(db.db);
        if(images)for(const auto& image:args){
            Statement link(db.db,"INSERT INTO run_inputs VALUES(?,?)");
            link.bind(1,id);
            link.bind(2,image.get<Id>());
            link.step();
        }
        return id;
    }
};
}
