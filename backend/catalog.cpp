#include "catalog.hpp"

#include <winsqlite/winsqlite3.h>
#include <opencv2/imgcodecs.hpp>

#include <charconv>
#include <optional>
#include <condition_variable>
#include <cstdlib>
#include <filesystem>
#include <memory>
#include <mutex>
#include <regex>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using Id = sqlite3_int64;
using httplib::Request;
using httplib::Response;

void json(Response& response, std::string body, int status = 200) {
    response.status = status;
    response.set_content(std::move(body), "application/json");
}

std::string json_string(std::string_view value) {
    const char hex[] = "0123456789abcdef";
    std::string result = "\"";
    for (unsigned char ch : value) {
        if (ch == '"' || ch == '\\') {
            result += '\\';
            result += static_cast<char>(ch);
        } else if (ch < 32) {
            result += "\\u00";
            result += hex[ch >> 4];
            result += hex[ch & 15];
        } else {
            result += static_cast<char>(ch);
        }
    }
    return result + '"';
}

class Database {
public:
    Database() {
        const auto* configured_directory = std::getenv("REMOTE_SENSING_DATA_DIR");
        const auto directory = std::filesystem::u8path(
            configured_directory ? configured_directory : REMOTE_DATA_DIR);
        std::filesystem::create_directories(directory);
        if (sqlite3_open((directory / "catalog.sqlite3").u8string().c_str(), &db) != SQLITE_OK) {
            const std::string message = db ? sqlite3_errmsg(db) : "SQLite allocation failed";
            sqlite3_close(db);
            throw std::runtime_error(message);
        }
    }
    ~Database() { sqlite3_close(db); }
    Database(const Database&) = delete;
    Database& operator=(const Database&) = delete;

    void exec(const char* sql) {
        if (sqlite3_exec(db, sql, nullptr, nullptr, nullptr) != SQLITE_OK) {
            throw std::runtime_error(sqlite3_errmsg(db));
        }
    }

    sqlite3* db = nullptr;
};

class Statement {
public:
    Statement(sqlite3* database, const char* sql) : database(database) {
        check(sqlite3_prepare_v2(database, sql, -1, &stmt, nullptr));
    }
    ~Statement() { sqlite3_finalize(stmt); }
    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bind(int pos, Id value) { check(sqlite3_bind_int64(stmt, pos, value)); }
    void bind(int pos, const std::string& value) {
        check(sqlite3_bind_text(stmt, pos, value.c_str(), static_cast<int>(value.size()), SQLITE_TRANSIENT));
    }
    void blob(int pos, const std::string& value) {
        check(sqlite3_bind_blob(stmt, pos, value.data(), static_cast<int>(value.size()), SQLITE_TRANSIENT));
    }
    bool step() {
        const auto code = sqlite3_step(stmt);
        if (code == SQLITE_ROW) { return true; }
        if (code == SQLITE_DONE) { return false; }
        check(code);
        return false;
    }
    Id number(int col) { return sqlite3_column_int64(stmt, col); }
    std::string text(int col) {
        const auto* data = reinterpret_cast<const char*>(sqlite3_column_text(stmt, col));
        return data ? std::string(data, sqlite3_column_bytes(stmt, col)) : std::string{};
    }
    std::string bytes(int col) {
        const auto* data = static_cast<const char*>(sqlite3_column_blob(stmt, col));
        return data ? std::string(data, sqlite3_column_bytes(stmt, col)) : std::string{};
    }

private:
    void check(int code) {
        if (code != SQLITE_OK) { throw std::runtime_error(sqlite3_errmsg(database)); }
    }

    sqlite3* database;
    sqlite3_stmt* stmt = nullptr;
};

std::optional<Id> bounded_integer(std::string_view value, Id min, Id max) {
    Id number = 0;
    const auto end = value.data() + value.size();
    const auto parsed = std::from_chars(value.data(), end, number);
    if (parsed.ec != std::errc{} || parsed.ptr != end || number < min || number > max) {
        return std::nullopt;
    }
    return number;
}

class Catalog {
public:
    explicit Catalog(httplib::Server::Handler handler) : analyze(std::move(handler)) {
        storage.exec(
            "PRAGMA busy_timeout=5000;PRAGMA foreign_keys=ON;"
            "CREATE TABLE IF NOT EXISTS surveys(id TEXT PRIMARY KEY, record TEXT NOT NULL, review TEXT NOT NULL);"
            "CREATE TABLE IF NOT EXISTS images("
            "id INTEGER PRIMARY KEY, name TEXT NOT NULL, area TEXT NOT NULL, captured TEXT NOT NULL,"
            "original BLOB NOT NULL, preview BLOB NOT NULL);"
            "CREATE TABLE IF NOT EXISTS tasks("
            "id INTEGER PRIMARY KEY, image_id INTEGER NOT NULL REFERENCES images(id),"
            "state TEXT NOT NULL, created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
            "threshold INTEGER, white INTEGER, total INTEGER, regions INTEGER,"
            "error TEXT NOT NULL DEFAULT '', result BLOB);"
            "UPDATE tasks SET state='queued' WHERE state='running';");
        Id schema_version = 0;
        {
            Statement version(storage.db, "PRAGMA user_version");
            if (version.step()) { schema_version = version.number(0); }
        }
        if (schema_version == 0) {
            storage.exec(
                "BEGIN;"
                "ALTER TABLE tasks ADD COLUMN requested_threshold TEXT NOT NULL DEFAULT 'auto';"
                "ALTER TABLE tasks ADD COLUMN min_region INTEGER NOT NULL DEFAULT 8;"
                "PRAGMA user_version=1;"
                "COMMIT;");
        }
        storage.exec(
            "CREATE TABLE IF NOT EXISTS catalog_ids(kind TEXT PRIMARY KEY,last_id INTEGER NOT NULL);"
            "INSERT OR IGNORE INTO catalog_ids SELECT 'image',COALESCE(MAX(id),0) FROM images;"
            "INSERT OR IGNORE INTO catalog_ids SELECT 'task',COALESCE(MAX(id),0) FROM tasks;"
            "CREATE TRIGGER IF NOT EXISTS remember_image_id AFTER INSERT ON images BEGIN "
            "UPDATE catalog_ids SET last_id=MAX(last_id,new.id) WHERE kind='image'; END;"
            "CREATE TRIGGER IF NOT EXISTS remember_task_id AFTER INSERT ON tasks BEGIN "
            "UPDATE catalog_ids SET last_id=MAX(last_id,new.id) WHERE kind='task'; END;");
        if (schema_version < 2) {
            storage.exec("BEGIN;"
                "ALTER TABLE images ADD COLUMN code TEXT COLLATE NOCASE;"
                "ALTER TABLE tasks ADD COLUMN code TEXT COLLATE NOCASE;"
                "CREATE UNIQUE INDEX image_code ON images(code);"
                "CREATE UNIQUE INDEX task_code ON tasks(code);"
                "PRAGMA user_version=2; COMMIT;");
        }
        worker = std::thread([this] { run(); });
    }

    ~Catalog() {
        {
            std::lock_guard<std::mutex> lock(mutex);
            stopping = true;
        }
        pending.notify_one();
        worker.join();
    }

    void add_image(const Request& request, Response& response) {
        Response checked;
        analyze(request, checked);
        if (checked.status >= 400) {
            response = std::move(checked);
            return;
        }

        const auto file = request.form.get_file("image");
        const auto name = request.form.get_field("name");
        const auto area = request.form.get_field("area");
        const auto captured = request.form.get_field("date");
        static const std::regex date_format(R"([0-9]{4}-[0-9]{2}-[0-9]{2})");
        const bool valid_date = captured.empty() ||
            std::regex_match(captured, date_format);
        if (name.empty() || name.size() > 240 || area.size() > 240 || !valid_date) {
            json(response, R"({"error":"Provide an image name and a date in YYYY-MM-DD format."})", 400);
            return;
        }

        // Normalize orientation so the browser preview and the analysis mask share a pixel grid.
        std::vector<unsigned char> png;
        try {
            const std::vector<unsigned char> bytes(file.content.begin(), file.content.end());
            const auto image = cv::imdecode(bytes, cv::IMREAD_COLOR | cv::IMREAD_IGNORE_ORIENTATION);
            if (!image.empty()) { cv::imencode(".png", image, png); }
        } catch (const cv::Exception&) {
            png.clear();
        }
        if (png.empty()) {
            json(response, R"({"error":"Could not create an image preview."})", 422);
            return;
        }

        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db, "INSERT INTO images(id,name,area,captured,original,preview) "
            "SELECT last_id+1,?,?,?,?,? FROM catalog_ids WHERE kind='image'");
        sql.bind(1, name);
        sql.bind(2, area);
        sql.bind(3, captured);
        sql.blob(4, file.content);
        sql.blob(5, std::string(reinterpret_cast<const char*>(png.data()), png.size()));
        sql.step();
        json(response, "{\"image_id\":" + std::to_string(sqlite3_last_insert_rowid(storage.db)) + "}", 201);
    }

    void edit_image(Id id, const Request& request, Response& response) {
        const auto name = request.form.get_field("name");
        const auto area = request.form.get_field("area");
        const auto date = request.form.get_field("date");
        static const std::regex date_format(R"([0-9]{4}-[0-9]{2}-[0-9]{2})");
        if (name.empty() || name.size() > 240 || area.size() > 240 ||
            (!date.empty() && !std::regex_match(date, date_format))) {
            json(response, R"({"error":"Enter a valid name, area and date (YYYY-MM-DD)."})", 400);
            return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        Statement update(storage.db, "UPDATE images SET name=?,area=?,captured=? WHERE id=?");
        update.bind(1, name);
        update.bind(2, area);
        update.bind(3, date);
        update.bind(4, id);
        update.step();
        if (!sqlite3_changes(storage.db)) {
            json(response, R"({"error":"Image not found."})", 404);
            return;
        }
        json(response, R"({"updated":true})");
    }

    void remove_image(Id id, Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement exists(storage.db, "SELECT 1 FROM images WHERE id=?");
        exists.bind(1, id);
        if (!exists.step()) {
            json(response, R"({"error":"Image not found."})", 404);
            return;
        }
        Statement active(storage.db, "SELECT 1 FROM tasks WHERE image_id=? AND state='running'");
        active.bind(1, id);
        if (active.step()) {
            json(response, R"({"error":"Wait for the running task to finish before deleting."})", 409);
            return;
        }

        storage.exec("BEGIN IMMEDIATE;");
        try {
            Statement tasks(storage.db, "DELETE FROM tasks WHERE image_id=?");
            tasks.bind(1, id);
            tasks.step();
            Statement image(storage.db, "DELETE FROM images WHERE id=?");
            image.bind(1, id);
            image.step();
            storage.exec("COMMIT;");
        } catch (...) {
            storage.exec("ROLLBACK;");
            throw;
        }
        json(response, R"({"deleted":true})");
    }

    void list_images(const Request& request, Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db,
            "SELECT id,name,area,captured,code FROM images WHERE instr(name,?)>0 OR ?='' "
            "ORDER BY id DESC");
        // Empty filters are optional; area and date are combined with the name filter below.
        const auto name = request.get_param_value("name");
        const auto area = request.get_param_value("area");
        const auto date = request.get_param_value("date");
        sql.bind(1, name);
        sql.bind(2, name);

        std::string result = "[";
        while (sql.step()) {
            const auto image_area = sql.text(2);
            const auto captured = sql.text(3);
            if ((!area.empty() && image_area.find(area) == std::string::npos) ||
                (!date.empty() && captured != date)) { continue; }
            if (result.size() > 1) { result += ','; }
            result += "{\"image_id\":" + std::to_string(sql.number(0)) +
                ",\"name\":" + json_string(sql.text(1)) + ",\"area\":" + json_string(image_area) + ",\"code\":" + json_string(sql.text(4)) +
                ",\"date\":" + json_string(captured) +
                ",\"preview_url\":\"/api/catalog/" + std::to_string(sql.number(0)) + "/preview\"}";
        }
        json(response, result + ']');
    }

    void add_task(Id image_id, const Request& request, Response& response) {
        const auto requested = request.has_param("threshold")
            ? request.get_param_value("threshold") : "auto";
        const auto min_region = bounded_integer(
            request.has_param("min_region") ? request.get_param_value("min_region") : "8", 1, 1000000);
        if (!min_region || (requested != "auto" && requested != "buildings" && !bounded_integer(requested, 0, 255))) {
            json(response, R"({"error":"Threshold must be 0 to 255 or auto. Minimum region size must be 1 to 1000000."})", 400);
            return;
        }
        {
            std::lock_guard<std::mutex> lock(mutex);
            Statement sql(storage.db,
                "INSERT INTO tasks(id,image_id,state,requested_threshold,min_region) "
                "SELECT (SELECT last_id+1 FROM catalog_ids WHERE kind='task'),id,'queued',?,? FROM images WHERE id=?");
            sql.bind(1, requested);
            sql.bind(2, *min_region);
            sql.bind(3, image_id);
            sql.step();
            if (sqlite3_changes(storage.db) == 0) {
                json(response, R"({"error":"Image not found."})", 404);
                return;
            }
            json(response, "{\"task_id\":" + std::to_string(sqlite3_last_insert_rowid(storage.db)) + "}", 202);
        }
        pending.notify_one();
    }

    void set_code(bool image, Id id, const Request& req, Response& res) {
        const auto code=req.form.get_field("code");
        if(code.empty() || code.size()>96 || code.front()=='#' || code.find_first_of("\r\n\t")!=std::string::npos) {
            json(res,R"({"error":"Invalid code"})",400); return;
        }
        std::lock_guard<std::mutex> lock(mutex);
        Statement duplicate(storage.db,image ? "SELECT id FROM images WHERE code=? AND id<>?" :
            "SELECT id FROM tasks WHERE code=? AND id<>?");
        duplicate.bind(1,code); duplicate.bind(2,id);
        if(duplicate.step()){json(res,R"({"error":"Code already used"})",409);return;}
        Statement update(storage.db,image?"UPDATE images SET code=? WHERE id=?":"UPDATE tasks SET code=? WHERE id=?");
        update.bind(1,code); update.bind(2,id); update.step();
        if(!sqlite3_changes(storage.db)){json(res,"{}",404);return;}
        json(res,"{}");
    }

    void remove_task(Id id, Response& res) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement state(storage.db,"SELECT state FROM tasks WHERE id=?");
        state.bind(1,id);
        if(!state.step()){json(res,"{}",404);return;}
        if(state.text(0)=="running"){json(res,R"({"error":"Task is running"})",409);return;}
        Statement remove(storage.db,"DELETE FROM tasks WHERE id=?");
        remove.bind(1,id);remove.step();
        json(res,"{}");
    }

    void list_tasks(Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db,
            "SELECT t.id,t.image_id,i.name,t.state,t.created,t.threshold,t.white,t.total,t.regions,t.error,"
            "t.requested_threshold,t.min_region,t.code FROM tasks t JOIN images i ON i.id=t.image_id ORDER BY t.id DESC");
        std::string result = "[";
        while (sql.step()) {
            if (result.size() > 1) { result += ','; }
            const auto id = std::to_string(sql.number(0));
            const auto state = sql.text(3);
            result += "{\"task_id\":" + id + ",\"image_id\":" + std::to_string(sql.number(1)) +
                ",\"name\":" + json_string(sql.text(2)) + ",\"state\":" + json_string(state) + ",\"code\":" + json_string(sql.text(12)) +
                ",\"created\":" + json_string(sql.text(4)) + ",\"error\":" + json_string(sql.text(9));
            result += ",\"requested_threshold\":" + json_string(sql.text(10)) +
                ",\"min_region\":" + std::to_string(sql.number(11));
            if (state == "completed") {
                result += ",\"threshold\":" + std::to_string(sql.number(5)) +
                    ",\"white\":" + std::to_string(sql.number(6)) +
                    ",\"total\":" + std::to_string(sql.number(7)) +
                    ",\"regions\":" + std::to_string(sql.number(8)) +
                    ",\"result_url\":\"/api/tasks/" + id + "/result\"";
            }
            result += '}';
        }
        json(response, result + ']');
    }

    void surveys(const Request& req, Response& res) {
        std::lock_guard<std::mutex> lock(mutex);
        if (req.method == "GET") {
            Statement query(storage.db,"SELECT record,review FROM surveys ORDER BY rowid DESC");
            std::string result="[";
            while(query.step()) {
                if(result.size()>1) result += ',';
                result += "{\"record\":" + json_string(query.text(0)) +
                          ",\"review\":" + json_string(query.text(1)) + "}";
            }
            json(res,result+"]");
            return;
        }
        const auto id=req.get_param_value("id");
        const auto note=req.get_param_value("review");
        if(id.empty() || id.size()>80 || note.size()>65536) {res.status=400; return;}
        if(req.method=="PATCH") {
            Statement update(storage.db,"UPDATE surveys SET review=? WHERE id=?");
            update.bind(1,note);update.bind(2,id);update.step();
            res.status=sqlite3_changes(storage.db)?204:404;
        } else {
            const auto body=req.get_param_value("record");
            if(body.empty() || body.size()>4000000) {res.status=400;return;}
            Statement add(storage.db,"INSERT OR IGNORE INTO surveys(id,record,review) VALUES(?,?,?)");
            add.bind(1,id);add.bind(2,body);add.bind(3,note);add.step();
            res.status=204;
        }
    }

    void get_original(Id id, Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db, "SELECT original FROM images WHERE id=?");
        sql.bind(1,id);
        if (!sql.step()) {response.status=404; return;}
        response.set_content(sql.bytes(0),"application/octet-stream");
    }

    void get_png(Id id, bool task, Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db, task
            ? "SELECT result FROM tasks WHERE id=? AND state='completed'"
            : "SELECT preview FROM images WHERE id=?");
        sql.bind(1, id);
        if (!sql.step()) {
            json(response, R"({"error":"Image result not found."})", 404);
            return;
        }
        response.set_content(sql.bytes(0), "image/png");
    }

private:
    void run() {
        std::unique_lock<std::mutex> lock(mutex);
        while (!stopping) {
            Id task_id = 0;
            Request request;
            {
                Statement sql(storage.db, "SELECT id,image_id,requested_threshold,min_region FROM tasks WHERE state='queued' ORDER BY id LIMIT 1");
                if (!sql.step()) {
                    pending.wait(lock);
                    continue;
                }
                task_id = sql.number(0);
                request.params.emplace("threshold", sql.text(2));
                request.params.emplace("min_region", std::to_string(sql.number(3)));
                Statement original(storage.db, "SELECT preview FROM images WHERE id=?");
                original.bind(1, sql.number(1));
                original.step();
                request.form.files.emplace("image", httplib::FormData{"image", original.bytes(0), "image", "", {}});
            }
            {
                Statement update(storage.db, "UPDATE tasks SET state='running' WHERE id=?");
                update.bind(1, task_id);
                update.step();
            }
            lock.unlock();
            request.path = request.get_param_value("threshold") == "buildings"
                ? "/api/images/buildings" : "/api/images/threshold";
            request.set_header("Content-Type", "multipart/form-data");
            Response output;
            try {
                analyze(request, output);
            } catch (const std::exception&) {
                output.status = 500;
            }
            lock.lock();
            if (output.get_header_value("Content-Type") == "image/png") {
                Statement save(storage.db,
                    "UPDATE tasks SET state='completed',threshold=?,white=?,total=?,regions=?,result=? WHERE id=?");
                save.bind(1, output.get_header_value("X-Threshold"));
                save.bind(2, output.get_header_value("X-White-Pixels"));
                save.bind(3, output.get_header_value("X-Total-Pixels"));
                save.bind(4, output.get_header_value("X-Region-Count"));
                save.blob(5, output.body);
                save.bind(6, task_id);
                save.step();
            } else {
                Statement save(storage.db, "UPDATE tasks SET state='failed',error=? WHERE id=?");
                const auto reason = output.get_header_value("X-Task-Error");
                save.bind(1, reason.empty() ? "Image segmentation failed." : reason);
                save.bind(2, task_id);
                save.step();
            }
        }
    }

    Database storage;
    httplib::Server::Handler analyze;
    std::mutex mutex;
    std::condition_variable pending;
    bool stopping = false;
    std::thread worker;
};

Id request_id(const Request& request) {
    const auto value = request.matches[1].str();
    Id id = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), id);
    return result.ec == std::errc{} ? id : 0;
}
}  // namespace

void register_catalog_routes(httplib::Server& server, httplib::Server::Handler analyze_image) {
    const auto catalog = std::make_shared<Catalog>(std::move(analyze_image));
    auto surveys = [catalog](const Request& req, Response& res) { catalog->surveys(req,res); };
    server.Get("/api/surveys",surveys);
    server.Post("/api/surveys",surveys);
    server.Patch("/api/surveys",surveys);
    server.Patch(R"(/api/(catalog|tasks)/([0-9]+)/code)", [catalog](const Request& req, Response& res) {
        const auto id=bounded_integer(req.matches[2].str(),1,INT64_MAX);
        if(!id){res.status=400;return;}
        catalog->set_code(req.matches[1].str()=="catalog",*id,req,res);
    });
    server.Delete(R"(/api/tasks/([0-9]+))",[catalog](const Request& req,Response& res){
        catalog->remove_task(request_id(req),res);
    });
    server.Post("/api/catalog", [catalog](const Request& req, Response& res) {
        catalog->add_image(req, res);
    });
    server.Get("/api/catalog", [catalog](const Request& req, Response& res) {
        catalog->list_images(req, res);
    });
    server.Patch(R"(/api/catalog/([0-9]+))", [catalog](const Request& req, Response& res) {
        catalog->edit_image(request_id(req), req, res);
    });
    server.Delete(R"(/api/catalog/([0-9]+))", [catalog](const Request& req, Response& res) {
        catalog->remove_image(request_id(req), res);
    });
    server.Get(R"(/api/catalog/([0-9]+)/original)", [catalog](const Request& req, Response& res) {
        catalog->get_original(request_id(req),res);
    });
    server.Get(R"(/api/catalog/([0-9]+)/preview)", [catalog](const Request& req, Response& res) {
        catalog->get_png(request_id(req), false, res);
    });
    server.Post(R"(/api/catalog/([0-9]+)/tasks)", [catalog](const Request& req, Response& res) {
        catalog->add_task(request_id(req), req, res);
    });
    server.Get("/api/tasks", [catalog](const Request&, Response& res) {
        catalog->list_tasks(res);
    });
    server.Get(R"(/api/tasks/([0-9]+)/result)", [catalog](const Request& req, Response& res) {
        catalog->get_png(request_id(req), true, res);
    });
}
