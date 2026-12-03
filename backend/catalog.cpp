#include "catalog.hpp"

#include <winsqlite/winsqlite3.h>
#include <opencv2/imgcodecs.hpp>

#include <charconv>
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

class Catalog {
public:
    explicit Catalog(httplib::Server::Handler handler) : analyze(std::move(handler)) {
        storage.exec(
            "PRAGMA foreign_keys=ON;"
            "CREATE TABLE IF NOT EXISTS images("
            "id INTEGER PRIMARY KEY, name TEXT NOT NULL, area TEXT NOT NULL, captured TEXT NOT NULL,"
            "original BLOB NOT NULL, preview BLOB NOT NULL);"
            "CREATE TABLE IF NOT EXISTS tasks("
            "id INTEGER PRIMARY KEY, image_id INTEGER NOT NULL REFERENCES images(id),"
            "state TEXT NOT NULL, created TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP,"
            "threshold INTEGER, white INTEGER, total INTEGER, regions INTEGER,"
            "error TEXT NOT NULL DEFAULT '', result BLOB);"
            "UPDATE tasks SET state='queued' WHERE state='running';");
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
        Statement sql(storage.db, "INSERT INTO images(name,area,captured,original,preview) VALUES(?,?,?,?,?)");
        sql.bind(1, name);
        sql.bind(2, area);
        sql.bind(3, captured);
        sql.blob(4, file.content);
        sql.blob(5, std::string(reinterpret_cast<const char*>(png.data()), png.size()));
        sql.step();
        json(response, "{\"image_id\":" + std::to_string(sqlite3_last_insert_rowid(storage.db)) + "}", 201);
    }

    void list_images(const Request& request, Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db,
            "SELECT id,name,area,captured FROM images WHERE instr(name,?)>0 OR ?='' "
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
                ",\"name\":" + json_string(sql.text(1)) + ",\"area\":" + json_string(image_area) +
                ",\"date\":" + json_string(captured) +
                ",\"preview_url\":\"/api/catalog/" + std::to_string(sql.number(0)) + "/preview\"}";
        }
        json(response, result + ']');
    }

    void add_task(Id image_id, Response& response) {
        {
            std::lock_guard<std::mutex> lock(mutex);
            Statement sql(storage.db,
                "INSERT INTO tasks(image_id,state) SELECT id,'queued' FROM images WHERE id=?");
            sql.bind(1, image_id);
            sql.step();
            if (sqlite3_changes(storage.db) == 0) {
                json(response, R"({"error":"Image not found."})", 404);
                return;
            }
            json(response, "{\"task_id\":" + std::to_string(sqlite3_last_insert_rowid(storage.db)) + "}", 202);
        }
        pending.notify_one();
    }

    void list_tasks(Response& response) {
        std::lock_guard<std::mutex> lock(mutex);
        Statement sql(storage.db,
            "SELECT t.id,t.image_id,i.name,t.state,t.created,t.threshold,t.white,t.total,t.regions,t.error "
            "FROM tasks t JOIN images i ON i.id=t.image_id ORDER BY t.id DESC");
        std::string result = "[";
        while (sql.step()) {
            if (result.size() > 1) { result += ','; }
            const auto id = std::to_string(sql.number(0));
            const auto state = sql.text(3);
            result += "{\"task_id\":" + id + ",\"image_id\":" + std::to_string(sql.number(1)) +
                ",\"name\":" + json_string(sql.text(2)) + ",\"state\":" + json_string(state) +
                ",\"created\":" + json_string(sql.text(4)) + ",\"error\":" + json_string(sql.text(9));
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
                Statement sql(storage.db, "SELECT id,image_id FROM tasks WHERE state='queued' ORDER BY id LIMIT 1");
                if (!sql.step()) {
                    pending.wait(lock);
                    continue;
                }
                task_id = sql.number(0);
                Statement original(storage.db, "SELECT original FROM images WHERE id=?");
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
            request.path = "/api/images/threshold";
            request.set_header("Content-Type", "multipart/form-data");
            request.params.emplace("threshold", "auto");
            request.params.emplace("min_region", "8");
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
                save.bind(1, std::string("Image segmentation failed."));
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
    server.Post("/api/catalog", [catalog](const Request& req, Response& res) {
        catalog->add_image(req, res);
    });
    server.Get("/api/catalog", [catalog](const Request& req, Response& res) {
        catalog->list_images(req, res);
    });
    server.Get(R"(/api/catalog/([0-9]+)/preview)", [catalog](const Request& req, Response& res) {
        catalog->get_png(request_id(req), false, res);
    });
    server.Post(R"(/api/catalog/([0-9]+)/tasks)", [catalog](const Request& req, Response& res) {
        catalog->add_task(request_id(req), res);
    });
    server.Get("/api/tasks", [catalog](const Request&, Response& res) {
        catalog->list_tasks(res);
    });
    server.Get(R"(/api/tasks/([0-9]+)/result)", [catalog](const Request& req, Response& res) {
        catalog->get_png(request_id(req), true, res);
    });
}
