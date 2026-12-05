// Schema-driven validation. `*.schema.json` files carry a UI descriptor and an
// optional JSON Schema (draft-07 subset) under "validate".
#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "wc/config.h"
#include "wc/fs.h"

namespace wc {

struct SchemaError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct EnumOption {
    std::string value;
    std::string label;
};
struct ValidationRules {
    std::optional<double> min;
    std::optional<double> max;
    OptString pattern;
    std::optional<std::uint64_t> min_len;
    std::optional<std::uint64_t> max_len;
};
struct ApplyHook {
    std::string kind;
    std::string target;
};
struct SchemaField {
    std::string id;
    std::string title;
    std::string field_type;
    bool required = false;
    std::vector<EnumOption> options;
    ValidationRules validation;
    std::string help;
    std::optional<ApplyHook> apply_hook;
};
struct SchemaGroup {
    std::string id;
    std::string title;
    std::vector<SchemaField> fields;
};
struct SchemaDescriptor {
    std::string id;
    std::string title;
    std::vector<SchemaGroup> groups;
    std::optional<Json> validate;
};

void to_json(Json& j, const EnumOption& v);
void from_json(const Json& j, EnumOption& v);
void to_json(Json& j, const ValidationRules& v);
void from_json(const Json& j, ValidationRules& v);
void to_json(Json& j, const ApplyHook& v);
void from_json(const Json& j, ApplyHook& v);
void to_json(Json& j, const SchemaField& v);
void from_json(const Json& j, SchemaField& v);
void to_json(Json& j, const SchemaGroup& v);
void from_json(const Json& j, SchemaGroup& v);
void to_json(Json& j, const SchemaDescriptor& v);
void from_json(const Json& j, SchemaDescriptor& v);

// Throws SchemaError for a malformed schema or a keyword this validator does
// not implement, so an unsupported rule is never silently ignored.
void check_schema(const Json& schema);
bool schema_accepts(const Json& schema, const Json& instance);

class Schema {
public:
    static Schema permissive();
    // A missing directory yields a permissive schema.
    static Schema load_dir(const fs::path& dir);

    void validate(const Config& config) const;  // throws SchemaError
    const std::vector<std::pair<std::string, SchemaDescriptor>>& descriptors() const {
        return descriptors_;
    }

private:
    struct Compiled {
        std::string stem;
        Json document;
    };
    std::vector<Compiled> validators_;
    std::vector<std::pair<std::string, SchemaDescriptor>> descriptors_;
    bool permissive_ = false;
};

}  // namespace wc
