#include "wc/schema.h"

#include <cmath>
#include <regex>
#include <set>

#include "wc/log.h"

namespace wc {

void to_json(Json& j, const EnumOption& v) { j = {{"value", v.value}, {"label", v.label}}; }
void from_json(const Json& j, EnumOption& v) {
    expect_object(j);
    required(j, "value", v.value);
    field(j, "label", v.label);
}
void to_json(Json& j, const ValidationRules& v) {
    j = {{"min", encode(v.min)},
         {"max", encode(v.max)},
         {"pattern", encode(v.pattern)},
         {"min_len", encode(v.min_len)},
         {"max_len", encode(v.max_len)}};
}
void from_json(const Json& j, ValidationRules& v) {
    expect_object(j);
    field(j, "min", v.min);
    field(j, "max", v.max);
    field(j, "pattern", v.pattern);
    field(j, "min_len", v.min_len);
    field(j, "max_len", v.max_len);
}
void to_json(Json& j, const ApplyHook& v) { j = {{"kind", v.kind}, {"target", v.target}}; }
void from_json(const Json& j, ApplyHook& v) {
    expect_object(j);
    required(j, "kind", v.kind);
    required(j, "target", v.target);
}
void to_json(Json& j, const SchemaField& v) {
    j = {{"id", v.id},
         {"title", v.title},
         {"field_type", v.field_type},
         {"required", v.required},
         {"options", encode(v.options)},
         {"validation", v.validation},
         {"help", v.help},
         {"apply_hook", encode(v.apply_hook)}};
}
void from_json(const Json& j, SchemaField& v) {
    expect_object(j);
    required(j, "id", v.id);
    field(j, "title", v.title);
    required(j, "field_type", v.field_type);
    field(j, "required", v.required);
    field(j, "options", v.options);
    field(j, "validation", v.validation);
    field(j, "help", v.help);
    field(j, "apply_hook", v.apply_hook);
}
void to_json(Json& j, const SchemaGroup& v) {
    j = {{"id", v.id}, {"title", v.title}, {"fields", encode(v.fields)}};
}
void from_json(const Json& j, SchemaGroup& v) {
    expect_object(j);
    required(j, "id", v.id);
    field(j, "title", v.title);
    field(j, "fields", v.fields);
}
void to_json(Json& j, const SchemaDescriptor& v) {
    j = {{"id", v.id},
         {"title", v.title},
         {"groups", encode(v.groups)},
         {"validate", encode(v.validate)}};
}
void from_json(const Json& j, SchemaDescriptor& v) {
    expect_object(j);
    required(j, "id", v.id);
    field(j, "title", v.title);
    field(j, "groups", v.groups);
    field(j, "validate", v.validate);
}

namespace {

// UTF-8 code points, which is what minLength/maxLength count.
std::size_t code_points(const std::string& s) {
    std::size_t n = 0;
    for (const unsigned char c : s) n += (c & 0xC0) != 0x80;
    return n;
}

bool is_type(const std::string& t, const Json& v) {
    if (t == "object") return v.is_object();
    if (t == "array") return v.is_array();
    if (t == "string") return v.is_string();
    if (t == "boolean") return v.is_boolean();
    if (t == "null") return v.is_null();
    if (t == "number") return v.is_number();
    if (t == "integer")
        return v.is_number_integer() ||
               (v.is_number_float() && std::floor(v.get<double>()) == v.get<double>());
    throw SchemaError("unknown type " + t);
}

std::regex make_regex(const std::string& pattern) {
    try {
        return std::regex(pattern, std::regex::ECMAScript);
    } catch (const std::regex_error& e) {
        throw SchemaError("bad pattern " + pattern + ": " + e.what());
    }
}

}  // namespace

void check_schema(const Json& s) {
    if (s.is_boolean()) return;
    if (!s.is_object()) throw SchemaError("schema must be an object or boolean");
    static const std::set<std::string> unsupported = {"$ref",           "if",
                                                      "then",           "else",
                                                      "dependencies",   "dependentRequired",
                                                      "contains",       "propertyNames",
                                                      "additionalItems"};
    for (const auto& [k, v] : s.items()) {
        if (unsupported.count(k)) throw SchemaError("unsupported schema keyword " + k);
        if (k == "properties" || k == "patternProperties") {
            if (!v.is_object()) throw SchemaError(k + " must be an object");
            for (const auto& [name, sub] : v.items()) {
                if (k == "patternProperties") make_regex(name);
                check_schema(sub);
            }
        } else if (k == "additionalProperties" || k == "not") {
            check_schema(v);
        } else if (k == "items") {
            if (v.is_array()) throw SchemaError("tuple-form items is unsupported");
            check_schema(v);
        } else if (k == "allOf" || k == "anyOf" || k == "oneOf") {
            if (!v.is_array() || v.empty()) throw SchemaError(k + " must be a non-empty array");
            for (const auto& sub : v) check_schema(sub);
        } else if (k == "pattern") {
            if (!v.is_string()) throw SchemaError("pattern must be a string");
            make_regex(v.get<std::string>());
        } else if (k == "type") {
            for (const auto& t : v.is_array() ? v : Json::array({v})) {
                if (!t.is_string()) throw SchemaError("type must be a string");
                is_type(t.get<std::string>(), Json(nullptr));
            }
        } else if (k == "required") {
            if (!v.is_array()) throw SchemaError("required must be an array");
        } else if (k == "enum") {
            if (!v.is_array()) throw SchemaError("enum must be an array");
        } else if (k == "minimum" || k == "maximum" || k == "exclusiveMinimum" ||
                   k == "exclusiveMaximum" || k == "multipleOf" || k == "minLength" ||
                   k == "maxLength" || k == "minItems" || k == "maxItems" || k == "minProperties" ||
                   k == "maxProperties") {
            if (!v.is_number()) throw SchemaError(k + " must be a number");
        }
    }
}

bool schema_accepts(const Json& s, const Json& v) {
    if (s.is_boolean()) return s.get<bool>();
    const auto has = [&](const char* k) { return s.contains(k); };
    const auto num = [&](const char* k) { return s.at(k).get<double>(); };

    if (has("type")) {
        const Json& t = s.at("type");
        bool any = false;
        for (const auto& one : t.is_array() ? t : Json::array({t}))
            any = any || is_type(one.get<std::string>(), v);
        if (!any) return false;
    }
    if (has("const") && v != s.at("const")) return false;
    if (has("enum")) {
        bool found = false;
        for (const auto& e : s.at("enum")) found = found || e == v;
        if (!found) return false;
    }
    if (v.is_number()) {
        const double n = v.get<double>();
        if (has("minimum") && n < num("minimum")) return false;
        if (has("maximum") && n > num("maximum")) return false;
        if (has("exclusiveMinimum") && n <= num("exclusiveMinimum")) return false;
        if (has("exclusiveMaximum") && n >= num("exclusiveMaximum")) return false;
        if (has("multipleOf")) {
            const double q = n / num("multipleOf");
            if (std::fabs(q - std::round(q)) > 1e-9) return false;
        }
    }
    if (v.is_string()) {
        const auto str = v.get<std::string>();
        const auto len = static_cast<double>(code_points(str));
        if (has("minLength") && len < num("minLength")) return false;
        if (has("maxLength") && len > num("maxLength")) return false;
        if (has("pattern")) {
            // std::regex recurses per character; bound the input it sees.
            if (str.size() > 4096) return false;
            if (!std::regex_search(str, make_regex(s.at("pattern").get<std::string>())))
                return false;
        }
    }
    if (v.is_array()) {
        const auto len = static_cast<double>(v.size());
        if (has("minItems") && len < num("minItems")) return false;
        if (has("maxItems") && len > num("maxItems")) return false;
        if (has("uniqueItems") && s.at("uniqueItems") == true) {
            for (std::size_t i = 0; i < v.size(); ++i)
                for (std::size_t k = i + 1; k < v.size(); ++k)
                    if (v[i] == v[k]) return false;
        }
        if (has("items"))
            for (const auto& e : v)
                if (!schema_accepts(s.at("items"), e)) return false;
    }
    if (v.is_object()) {
        const auto len = static_cast<double>(v.size());
        if (has("minProperties") && len < num("minProperties")) return false;
        if (has("maxProperties") && len > num("maxProperties")) return false;
        if (has("required"))
            for (const auto& r : s.at("required"))
                if (!v.contains(r.get<std::string>())) return false;
        for (const auto& [key, value] : v.items()) {
            bool matched = false;
            if (has("properties") && s.at("properties").contains(key)) {
                matched = true;
                if (!schema_accepts(s.at("properties").at(key), value)) return false;
            }
            if (has("patternProperties"))
                for (const auto& [pat, sub] : s.at("patternProperties").items())
                    if (std::regex_search(key, make_regex(pat))) {
                        matched = true;
                        if (!schema_accepts(sub, value)) return false;
                    }
            if (!matched && has("additionalProperties") &&
                !schema_accepts(s.at("additionalProperties"), value))
                return false;
        }
    }
    if (has("allOf"))
        for (const auto& sub : s.at("allOf"))
            if (!schema_accepts(sub, v)) return false;
    if (has("anyOf")) {
        bool any = false;
        for (const auto& sub : s.at("anyOf")) any = any || schema_accepts(sub, v);
        if (!any) return false;
    }
    if (has("oneOf")) {
        int hits = 0;
        for (const auto& sub : s.at("oneOf")) hits += schema_accepts(sub, v);
        if (hits != 1) return false;
    }
    if (has("not") && schema_accepts(s.at("not"), v)) return false;
    return true;
}

Schema Schema::permissive() {
    Schema s;
    s.permissive_ = true;
    return s;
}

Schema Schema::load_dir(const fs::path& dir) {
    Schema out;
    if (!fs::exists(dir)) {
        spdlog::warn("schema dir {} missing — permissive mode", dir.string());
        out.permissive_ = true;
        return out;
    }
    const std::string suffix = ".schema.json";
    // Sorted, so the section order is stable.
    std::set<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir)) {
        const auto name = entry.path().filename().string();
        if (name.size() >= suffix.size() &&
            name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
            files.insert(entry.path());
    }
    for (const auto& path : files) {
        const auto name = path.filename().string();
        const auto stem = name.substr(0, name.size() - suffix.size());
        SchemaDescriptor descriptor;
        Json document;
        try {
            const Json value = parse_json(read_file(path));
            descriptor = parse_as<SchemaDescriptor>(value);
            document = descriptor.validate ? *descriptor.validate : value;
        } catch (const JsonError& e) {
            throw SchemaError("schema parse error: " + std::string(e.what()));
        }
        try {
            check_schema(document);
        } catch (const SchemaError& e) {
            throw SchemaError("compile " + stem + ": " + e.what());
        }
        out.validators_.push_back({stem, std::move(document)});
        out.descriptors_.emplace_back(stem, std::move(descriptor));
    }
    return out;
}

void Schema::validate(const Config& config) const {
    if (permissive_) return;
    const Json whole = config;
    for (std::size_t i = 0; i < validators_.size(); ++i) {
        const auto& stem = validators_[i].stem;
        const auto& id = descriptors_[i].second.id;
        Json target = nullptr;
        if (id.rfind("app:", 0) == 0) {
            const auto& apps = whole.at("app_settings");
            if (apps.contains(stem)) target = apps.at(stem);
        } else if (whole.contains(stem)) {
            target = whole.at(stem);
        }
        if (target.is_null()) continue;
        if (!schema_accepts(validators_[i].document, target))
            throw SchemaError("section " + id + ": validation failed");
    }
}

}  // namespace wc
