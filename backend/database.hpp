#pragma once
#include <winsqlite/winsqlite3.h>
#include <filesystem>
#include <cstdlib>
#include <stdexcept>
#include <string>
namespace remote {
using Id=sqlite3_int64;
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

}
