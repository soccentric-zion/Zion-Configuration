#include "wc/users.h"

#include <algorithm>
#include <system_error>

#include "wc/crypto.h"
#include "wc/sqlite.h"

namespace wc {

namespace {
using K = UserError::Kind;

constexpr const char* kInit =
    "CREATE TABLE IF NOT EXISTS users (username TEXT PRIMARY KEY,"
    " password_hash TEXT NOT NULL, role TEXT NOT NULL);"
    "CREATE TABLE IF NOT EXISTS groups (name TEXT PRIMARY KEY);"
    "CREATE TABLE IF NOT EXISTS group_members (group_name TEXT NOT NULL,"
    " username TEXT NOT NULL, PRIMARY KEY (group_name, username));";

template <class F>
auto guarded(F&& f) {
    try {
        return f();
    } catch (const sql::Error& e) {
        throw UserError(K::Sqlite, std::string("sqlite error: ") + e.what());
    } catch (const JsonError& e) {
        throw UserError(K::Parse, std::string("parse error: ") + e.what());
    } catch (const std::system_error& e) {
        throw UserError(K::Io, std::string("io error: ") + e.what());
    }
}

std::string make_hash(const std::string& password) {
    try {
        return hash_password(password);
    } catch (const CryptoError& e) {
        throw UserError(K::Hash, std::string("hash error: ") + e.what());
    }
}

bool contains(const std::vector<std::string>& v, const std::string& s) {
    return std::find(v.begin(), v.end(), s) != v.end();
}
void erase_value(std::vector<std::string>& v, const std::string& s) {
    v.erase(std::remove(v.begin(), v.end(), s), v.end());
}

void save_sqlite(const UserStore& store, const fs::path& path) {
    if (path.has_parent_path()) make_dirs(path.parent_path());
    sql::Connection conn(path);
    conn.exec(kInit);
    sql::Transaction tx(conn);
    conn.exec("DELETE FROM group_members; DELETE FROM groups; DELETE FROM users;");
    for (const auto& u : store.users)
        conn.prepare("INSERT INTO users (username, password_hash, role) VALUES (?1, ?2, ?3)")
            .bind(1, u.username)
            .bind(2, u.password_hash)
            .bind(3, std::string(role_name(u.role)))
            .run();
    for (const auto& g : store.groups) {
        conn.prepare("INSERT INTO groups (name) VALUES (?1)").bind(1, g.name).run();
        for (const auto& m : g.members)
            conn.prepare("INSERT INTO group_members (group_name, username) VALUES (?1, ?2)")
                .bind(1, g.name)
                .bind(2, m)
                .run();
    }
    tx.commit();
}

std::vector<std::string> column(sql::Connection& conn, const std::string& query,
                                const std::string& arg) {
    std::vector<std::string> out;
    auto st = conn.prepare(query);
    st.bind(1, arg);
    while (st.step()) out.push_back(st.text(0));
    return out;
}

UserStore load_sqlite(const fs::path& path) {
    if (path.has_parent_path()) make_dirs(path.parent_path());
    sql::Connection conn(path);
    conn.exec(kInit);
    UserStore store;
    auto users = conn.prepare("SELECT username, password_hash, role FROM users ORDER BY username");
    while (users.step()) {
        UserRecord u;
        u.username = users.text(0);
        u.password_hash = users.text(1);
        u.role = parse_role(users.text(2));
        u.groups = column(conn,
                          "SELECT group_name FROM group_members WHERE username = ?1"
                          " ORDER BY group_name",
                          u.username);
        store.users.push_back(std::move(u));
    }
    auto groups = conn.prepare("SELECT name FROM groups ORDER BY name");
    while (groups.step()) {
        GroupRecord g;
        g.name = groups.text(0);
        g.members = column(
            conn, "SELECT username FROM group_members WHERE group_name = ?1 ORDER BY username",
            g.name);
        store.groups.push_back(std::move(g));
    }
    if (store.users.empty()) {
        const auto legacy = path.parent_path() / "users.json";
        if (fs::exists(legacy)) {
            auto imported = parse_as<UserStore>(parse_json(read_file(legacy)));
            save_sqlite(imported, path);
            return imported;
        }
    }
    return store;
}
}  // namespace

const char* role_name(Role r) {
    switch (r) {
        case Role::Admin:
            return "admin";
        case Role::Operator:
            return "operator";
        case Role::Viewer:
            break;
    }
    return "viewer";
}

Role parse_role(const std::string& s) {
    if (s == "admin") return Role::Admin;
    if (s == "operator") return Role::Operator;
    if (s == "viewer") return Role::Viewer;
    throw UserError(K::InvalidRole, "invalid role: " + s);
}

void to_json(Json& j, const Role& v) { j = role_name(v); }
void from_json(const Json& j, Role& v) {
    std::string s;
    decode(j, s);
    if (s == "admin")
        v = Role::Admin;
    else if (s == "operator")
        v = Role::Operator;
    else if (s == "viewer")
        v = Role::Viewer;
    else
        throw JsonError("unknown role " + s);
}
void to_json(Json& j, const UserRecord& v) {
    j = {{"username", v.username},
         {"password_hash", v.password_hash},
         {"role", v.role},
         {"groups", v.groups}};
}
void from_json(const Json& j, UserRecord& v) {
    expect_object(j);
    required(j, "username", v.username);
    required(j, "password_hash", v.password_hash);
    required(j, "role", v.role);
    field(j, "groups", v.groups);
}
void to_json(Json& j, const GroupRecord& v) { j = {{"name", v.name}, {"members", v.members}}; }
void from_json(const Json& j, GroupRecord& v) {
    expect_object(j);
    required(j, "name", v.name);
    field(j, "members", v.members);
}
void to_json(Json& j, const UserStore& v) {
    j = {{"users", encode(v.users)}, {"groups", encode(v.groups)}};
}
void from_json(const Json& j, UserStore& v) {
    expect_object(j);
    required(j, "users", v.users);
    field(j, "groups", v.groups);
}

UserStore UserStore::load(const fs::path& path) {
    return guarded([&] {
        if (path.extension() == ".db") return load_sqlite(path);
        if (!fs::exists(path)) return UserStore{};
        return parse_as<UserStore>(parse_json(read_file(path)));
    });
}

void UserStore::save(const fs::path& path) const {
    guarded([&] {
        if (path.extension() == ".db") {
            save_sqlite(*this, path);
            return 0;
        }
        if (path.has_parent_path()) make_dirs(path.parent_path());
        auto tmp = path;
        tmp.replace_extension(".json.tmp");
        write_file(tmp, Json(*this).dump(2));
        fs::rename(tmp, path);
        return 0;
    });
}

const UserRecord* UserStore::find(const std::string& username) const {
    for (const auto& u : users)
        if (u.username == username) return &u;
    return nullptr;
}

UserRecord& UserStore::require_user(const std::string& username) {
    for (auto& u : users)
        if (u.username == username) return u;
    throw UserError(K::NotFound, "user not found: " + username);
}

GroupRecord& UserStore::require_group(const std::string& name) {
    for (auto& g : groups)
        if (g.name == name) return g;
    throw UserError(K::GroupNotFound, "group not found: " + name);
}

Role UserStore::authenticate(const std::string& username, const std::string& password) const {
    const auto* user = find(username);
    if (!user) throw UserError(K::NotFound, "user not found: " + username);
    switch (verify_password(password, user->password_hash)) {
        case Verify::Ok:
            return user->role;
        case Verify::Mismatch:
            throw UserError(K::InvalidCredentials, "invalid credentials");
        case Verify::BadHash:
            break;
    }
    throw UserError(K::Hash, "hash error: unreadable password hash");
}

void UserStore::add(const std::string& username, const std::string& password, Role role) {
    if (find(username)) throw UserError(K::Exists, "user already exists: " + username);
    users.push_back({username, make_hash(password), role, {}});
}

void UserStore::set_password(const std::string& username, const std::string& password) {
    auto& u = require_user(username);
    u.password_hash = make_hash(password);
}

std::size_t UserStore::admin_count() const {
    return static_cast<std::size_t>(std::count_if(
        users.begin(), users.end(), [](const UserRecord& u) { return u.role == Role::Admin; }));
}

void UserStore::set_role(const std::string& username, Role role) {
    auto& u = require_user(username);
    if (u.role == Role::Admin && role != Role::Admin && admin_count() <= 1)
        throw UserError(K::LastAdmin, "last admin cannot be removed or demoted");
    u.role = role;
}

void UserStore::remove(const std::string& username) {
    const auto* u = find(username);
    if (u && u->role == Role::Admin && admin_count() <= 1)
        throw UserError(K::LastAdmin, "last admin cannot be removed or demoted");
    users.erase(std::remove_if(users.begin(), users.end(),
                               [&](const UserRecord& r) { return r.username == username; }),
                users.end());
    for (auto& g : groups) erase_value(g.members, username);
}

void UserStore::add_group(const std::string& name) {
    for (const auto& g : groups)
        if (g.name == name) throw UserError(K::GroupExists, "group already exists: " + name);
    groups.push_back({name, {}});
}

void UserStore::remove_group(const std::string& name) {
    require_group(name);
    const std::string doomed = name;  // `name` may alias the erased element
    groups.erase(std::remove_if(groups.begin(), groups.end(),
                                [&](const GroupRecord& g) { return g.name == doomed; }),
                 groups.end());
    for (auto& u : users) erase_value(u.groups, doomed);
}

void UserStore::add_member(const std::string& group, const std::string& username) {
    if (!find(username)) throw UserError(K::NotFound, "user not found: " + username);
    auto& g = require_group(group);
    if (contains(g.members, username))
        throw UserError(K::MembershipExists, "user is already a member of group: " + username);
    g.members.push_back(username);
    require_user(username).groups.push_back(group);
}

void UserStore::remove_member(const std::string& group, const std::string& username) {
    auto& g = require_group(group);
    if (!contains(g.members, username))
        throw UserError(K::MembershipNotFound, "user is not a member of group: " + username);
    erase_value(g.members, username);
    for (auto& u : users)
        if (u.username == username) erase_value(u.groups, group);
}

}  // namespace wc
