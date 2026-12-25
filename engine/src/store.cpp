#include "wc/store.h"

#include <algorithm>
#include <system_error>

#include "wc/log.h"
#include "wc/sqlite.h"

namespace wc {

namespace {

constexpr const char* kInit =
    "PRAGMA journal_mode = WAL;"
    "PRAGMA foreign_keys = ON;"
    "CREATE TABLE IF NOT EXISTS config_state ("
    " id INTEGER PRIMARY KEY CHECK (id = 1),"
    " schema_version INTEGER NOT NULL,"
    " config_json TEXT NOT NULL,"
    " updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);"
    "CREATE TABLE IF NOT EXISTS config_state_backup ("
    " id INTEGER PRIMARY KEY CHECK (id = 1),"
    " schema_version INTEGER NOT NULL,"
    " config_json TEXT NOT NULL,"
    " updated_at TEXT NOT NULL DEFAULT CURRENT_TIMESTAMP);";

// Run `f`, translating library errors into StoreError.
template <class F>
auto guarded(F&& f) {
    try {
        return f();
    } catch (const sql::Error& e) {
        throw StoreError(StoreError::Kind::Sqlite, e.what(),
                         std::string("sqlite error: ") + e.what());
    } catch (const JsonError& e) {
        throw StoreError(StoreError::Kind::Parse, e.what(),
                         std::string("config serialization error: ") + e.what());
    } catch (const SchemaError& e) {
        throw StoreError(StoreError::Kind::Schema, e.what(),
                         std::string("schema error: schema validation error: ") + e.what());
    } catch (const std::system_error& e) {
        throw StoreError(StoreError::Kind::Io, e.what(), std::string("io error: ") + e.what());
    }
}

void write_row(sql::Connection& conn, const ConfigFile& file) {
    const std::string raw = Json(file.config).dump();
    sql::Transaction tx(conn);
    conn.prepare(
            "INSERT OR REPLACE INTO config_state_backup"
            " (id, schema_version, config_json, updated_at)"
            " SELECT id, schema_version, config_json, updated_at"
            " FROM config_state WHERE id = 1")
        .run();
    conn.prepare(
            "INSERT INTO config_state (id, schema_version, config_json) VALUES (1, ?1, ?2)"
            " ON CONFLICT(id) DO UPDATE SET schema_version = excluded.schema_version,"
            " config_json = excluded.config_json, updated_at = CURRENT_TIMESTAMP")
        .bind(1, static_cast<std::int64_t>(file.schema_version))
        .bind(2, raw)
        .run();
    tx.commit();
}

std::optional<ConfigFile> read_row(sql::Connection& conn, const char* table) {
    auto st = conn.prepare(std::string("SELECT schema_version, config_json FROM ") + table +
                           " WHERE id = 1");
    if (!st.step()) return std::nullopt;
    ConfigFile file;
    file.schema_version = static_cast<std::uint32_t>(st.integer(0));
    file.config = parse_as<Config>(parse_json(st.text(1)));
    return file;
}

}  // namespace

void to_json(Json& j, const ConfigFile& v) {
    j = {{"schema_version", v.schema_version}, {"config", v.config}};
}
void from_json(const Json& j, ConfigFile& v) {
    expect_object(j);
    required(j, "schema_version", v.schema_version);
    field(j, "config", v.config);
}

std::optional<ConfigFile> ConfigStore::current() const {
    const std::lock_guard lock(shared_->mu);
    return shared_->current;
}

void ConfigStore::set_current(std::optional<ConfigFile> file) const {
    const std::lock_guard lock(shared_->mu);
    shared_->current = std::move(file);
}

void ConfigStore::forget() const {
    const std::lock_guard lock(shared_->disk);
    set_current(std::nullopt);
}

ConfigFile ConfigStore::load() const {
    if (auto file = current()) return *std::move(file);
    const std::lock_guard lock(shared_->disk);
    return read();
}

ConfigFile ConfigStore::read() const {
    if (auto known = current()) return *std::move(known);
    ConfigFile file = guarded([&] {
        make_dirs(sysroot_.webconfig_dir());
        sql::Connection conn(file_path());
        conn.exec(kInit);
        auto row = read_row(conn, "config_state");
        if (!row) {
            ConfigFile fresh;
            const auto legacy = sysroot_.webconfig_dir() / "config.json";
            if (fs::exists(legacy)) {
                spdlog::info("importing legacy JSON config {} into SQLite", legacy.string());
                fresh = parse_as<ConfigFile>(parse_json(read_file(legacy)));
            } else {
                spdlog::info("no live config found — seeding defaults from board YAML layer");
                fresh.config = defaults_;
            }
            write_row(conn, fresh);
            return fresh;
        }
        if (row->schema_version > kConfigSchemaVersion) {
            const std::string m = "file=" + std::to_string(row->schema_version) +
                                  " engine=" + std::to_string(kConfigSchemaVersion);
            throw StoreError(StoreError::Kind::Version, m, "schema version mismatch: " + m);
        }
        if (row->schema_version < kConfigSchemaVersion) {
            const auto v = std::to_string(row->schema_version);
            throw StoreError(StoreError::Kind::Migration, v,
                             "no migration registered for schema version " + v);
        }
        return *row;
    });
    set_current(file);
    return file;
}

void ConfigStore::check(const ConfigFile& file) const {
    guarded([&] {
        schema_.validate(file.config);
        return 0;
    });
}

void ConfigStore::write(const ConfigFile& file) const {
    check(file);
    try {
        guarded([&] {
            make_dirs(sysroot_.webconfig_dir());
            sql::Connection conn(file_path());
            conn.exec(kInit);
            write_row(conn, file);
            return 0;
        });
    } catch (const StoreError&) {
        set_current(std::nullopt);  // a failed commit may still have reached the disk
        throw;
    }
    set_current(file);
    spdlog::info("config committed to SQLite");
}

void ConfigStore::commit(const ConfigFile& file) const {
    const std::lock_guard lock(shared_->disk);
    write(file);
}

ConfigFile ConfigStore::update(const std::function<void(Config&)>& f) const {
    const std::lock_guard lock(shared_->disk);
    ConfigFile file = read();
    f(file.config);
    write(file);
    return file;
}

std::optional<ConfigFile> ConfigStore::load_backup() const {
    return guarded([&]() -> std::optional<ConfigFile> {
        if (!fs::exists(file_path())) return std::nullopt;
        sql::Connection conn(file_path());
        conn.exec(kInit);
        return read_row(conn, "config_state_backup");
    });
}

std::vector<std::string> ConfigStore::drop_moved() const {
    const std::lock_guard lock(shared_->disk);
    set_current(std::nullopt);
    return guarded([&] {
        std::vector<std::string> moved;
        if (!fs::exists(file_path())) return moved;
        sql::Connection conn(file_path());
        conn.exec(kInit);
        conn.exec("PRAGMA secure_delete = ON;");  // passwords must not stay on disk
        sql::Transaction tx(conn);
        for (const std::string table : {"config_state", "config_state_backup"}) {
            Json raw;
            {
                auto st = conn.prepare("SELECT config_json FROM " + table + " WHERE id = 1");
                if (!st.step()) continue;
                raw = parse_json(st.text(0));
            }
            const auto found = removed_settings(raw);
            if (found.empty()) continue;
            for (const auto& path : found) {
                const Json::json_pointer p(path);
                raw[p.parent_pointer()].erase(p.back());
                if (std::find(moved.begin(), moved.end(), path) == moved.end())
                    moved.push_back(path);
            }
            conn.prepare("UPDATE " + table + " SET config_json = ?1 WHERE id = 1")
                .bind(1, raw.dump())
                .run();
        }
        tx.commit();
        if (!moved.empty()) conn.exec("PRAGMA wal_checkpoint(TRUNCATE);");
        return moved;
    });
}

}  // namespace wc
