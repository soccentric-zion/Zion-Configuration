// Canonical config store: one JSON tree in SQLite (<data>/webconfig/config.db)
// with a one-step backup row.
#pragma once
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>

#include "wc/config.h"
#include "wc/schema.h"
#include "wc/sysroot.h"

namespace wc {

class StoreError : public std::runtime_error {
public:
    enum class Kind { NotFound, Parse, Sqlite, Validation, Io, Version, Migration, Schema };
    StoreError(Kind kind, const std::string& message, const std::string& what)
        : std::runtime_error(what), kind_(kind), message_(message) {}
    Kind kind() const { return kind_; }
    const std::string& message() const { return message_; }
    static StoreError validation(const std::string& m) {
        return {Kind::Validation, m, "schema validation failed: " + m};
    }

private:
    Kind kind_;
    std::string message_;
};

struct ConfigFile {
    std::uint32_t schema_version = kConfigSchemaVersion;
    Config config;
};
void to_json(Json& j, const ConfigFile& v);
void from_json(const Json& j, ConfigFile& v);

// Thread-safe. Reads come from memory: while an update fills the card, the disk
// can take many seconds. Copies share that memory.
class ConfigStore {
public:
    ConfigStore(Sysroot sysroot, Schema schema, Config defaults = {})
        : sysroot_(std::move(sysroot)),
          schema_(std::move(schema)),
          defaults_(std::move(defaults)) {}

    ConfigFile load() const;
    void check(const ConfigFile& file) const;   // throws if commit would refuse it
    void commit(const ConfigFile& file) const;  // validates first
    ConfigFile update(const std::function<void(Config&)>& f) const;
    void forget() const;  // the database was changed by others: read it again
    std::optional<ConfigFile> load_backup() const;
    // Removes the settings that moved to istate from the database, including
    // the passwords among them. Returns what was removed.
    std::vector<std::string> drop_moved() const;
    fs::path file_path() const { return sysroot_.webconfig_dir() / "config.db"; }

private:
    struct Shared {
        std::mutex disk;  // held while reading or changing the database
        std::mutex mu;    // guards `current`, never held during disk access
        std::optional<ConfigFile> current;
    };
    std::optional<ConfigFile> current() const;
    void set_current(std::optional<ConfigFile> file) const;
    // With shared_->disk held.
    ConfigFile read() const;
    void write(const ConfigFile& file) const;

    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    Sysroot sysroot_;
    Schema schema_;
    Config defaults_;
};

}  // namespace wc
