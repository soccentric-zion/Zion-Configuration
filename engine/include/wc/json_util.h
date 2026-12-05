// Strict JSON field readers with serde-like rules: unknown keys are ignored,
// a missing key takes the given fallback, a wrong type is an error.
#pragma once
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <vector>

#include <nlohmann/json.hpp>

namespace wc {

using Json = nlohmann::json;

struct JsonError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

inline void expect_object(const Json& j) {
    if (!j.is_object()) throw JsonError("expected a JSON object");
}

template <class T>
struct is_vector : std::false_type {};
template <class T>
struct is_vector<std::vector<T>> : std::true_type {};
template <class T>
struct is_optional : std::false_type {};
template <class T>
struct is_optional<std::optional<T>> : std::true_type {};

// decode<T>: one JSON value into T.
template <class T>
void decode(const Json& v, T& out) {
    if constexpr (std::is_same_v<T, Json>) {
        out = v;
    } else if constexpr (std::is_same_v<T, bool>) {
        if (!v.is_boolean()) throw JsonError("expected a boolean");
        out = v.get<bool>();
    } else if constexpr (std::is_integral_v<T>) {
        if (v.is_number_unsigned()) {
            const auto n = v.get<std::uint64_t>();
            if (n > static_cast<std::uint64_t>(std::numeric_limits<T>::max()))
                throw JsonError("integer out of range");
            out = static_cast<T>(n);
        } else if (v.is_number_integer()) {
            const auto n = v.get<std::int64_t>();
            if (n < static_cast<std::int64_t>(std::numeric_limits<T>::min()) ||
                (n > 0 && static_cast<std::uint64_t>(n) >
                              static_cast<std::uint64_t>(std::numeric_limits<T>::max())))
                throw JsonError("integer out of range");
            out = static_cast<T>(n);
        } else {
            throw JsonError("expected an integer");
        }
    } else if constexpr (std::is_floating_point_v<T>) {
        if (!v.is_number()) throw JsonError("expected a number");
        out = v.get<T>();
    } else if constexpr (std::is_same_v<T, std::string>) {
        if (!v.is_string()) throw JsonError("expected a string");
        out = v.get<std::string>();
    } else if constexpr (is_optional<T>::value) {
        if (v.is_null()) {
            out.reset();
        } else {
            typename T::value_type inner{};
            decode(v, inner);
            out = std::move(inner);
        }
    } else if constexpr (is_vector<T>::value) {
        if (!v.is_array()) throw JsonError("expected an array");
        out.clear();
        for (const auto& e : v) {
            typename T::value_type inner{};
            decode(e, inner);
            out.push_back(std::move(inner));
        }
    } else if constexpr (std::is_same_v<T, std::map<std::string, std::string>>) {
        expect_object(v);
        out.clear();
        for (const auto& [k, e] : v.items()) decode(e, out[k]);
    } else {
        from_json(v, out);  // user types, found by ADL
    }
}

template <class T>
Json encode(const T& v) {
    if constexpr (is_optional<T>::value) {
        return v ? encode(*v) : Json(nullptr);
    } else if constexpr (is_vector<T>::value) {
        Json a = Json::array();
        for (const auto& e : v) a.push_back(encode(e));
        return a;
    } else {
        return Json(v);
    }
}

// Missing key: `out` becomes `fallback`.
template <class T, class U>
void field(const Json& j, const char* key, T& out, const U& fallback) {
    const auto it = j.find(key);
    if (it == j.end()) {
        out = fallback;
        return;
    }
    try {
        decode(*it, out);
    } catch (const JsonError& e) {
        throw JsonError(std::string(key) + ": " + e.what());
    }
}

// Missing key: `out` becomes T{}.
template <class T>
void field(const Json& j, const char* key, T& out) {
    field(j, key, out, T{});
}

template <class T>
void required(const Json& j, const char* key, T& out) {
    if (!j.contains(key)) throw JsonError(std::string("missing field `") + key + "`");
    field(j, key, out, T{});
}

template <class T>
T parse_as(const Json& j) {
    T out{};
    decode(j, out);
    return out;
}

inline Json parse_json(const std::string& text) {
    try {
        return Json::parse(text);
    } catch (const Json::parse_error& e) {
        throw JsonError(e.what());
    }
}

}  // namespace wc
