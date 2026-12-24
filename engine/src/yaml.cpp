#include "wc/yaml.h"

#include <cerrno>
#include <cstdlib>

#include <yaml-cpp/yaml.h>

namespace wc {

namespace {

// YAML core-schema scalar resolution; quoted scalars stay strings.
Json yaml_scalar(const YAML::Node& n) {
    const std::string s = n.Scalar();
    if (n.Tag() == "!") return s;
    if (s.empty() || s == "~" || s == "null" || s == "Null" || s == "NULL") return nullptr;
    if (s == "true" || s == "True" || s == "TRUE") return true;
    if (s == "false" || s == "False" || s == "FALSE") return false;
    char* end = nullptr;
    errno = 0;
    const bool hex = s.rfind("0x", 0) == 0;
    const long long i = std::strtoll(s.c_str(), &end, hex ? 16 : 10);
    if (errno == 0 && end && *end == '\0') {
        if (i >= 0) return static_cast<std::uint64_t>(i);
        return static_cast<std::int64_t>(i);
    }
    if (s.find_first_not_of("0123456789+-.eE") == std::string::npos &&
        s.find_first_of("0123456789") != std::string::npos) {
        errno = 0;
        const double d = std::strtod(s.c_str(), &end);
        if (errno == 0 && end && *end == '\0') return d;
    }
    return s;
}

Json convert(const YAML::Node& n, int depth) {
    if (depth > 64) throw JsonError("nesting too deep");
    switch (n.Type()) {
        case YAML::NodeType::Map: {
            Json o = Json::object();
            for (const auto& kv : n) o[kv.first.Scalar()] = convert(kv.second, depth + 1);
            return o;
        }
        case YAML::NodeType::Sequence: {
            Json a = Json::array();
            for (const auto& e : n) a.push_back(convert(e, depth + 1));
            return a;
        }
        case YAML::NodeType::Scalar:
            return yaml_scalar(n);
        default:
            return nullptr;
    }
}

}  // namespace

Json yaml_to_json(const std::string& text) {
    try {
        return convert(YAML::Load(text), 0);
    } catch (const YAML::Exception& e) {
        throw JsonError(e.what());
    }
}

}  // namespace wc
