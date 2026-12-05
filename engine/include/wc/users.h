// Web-UI users and groups, stored in SQLite (path ending .db) or JSON.
#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "wc/fs.h"
#include "wc/json_util.h"

namespace wc {

class UserError : public std::runtime_error {
public:
    enum class Kind {
        Io,
        Parse,
        Sqlite,
        Hash,
        NotFound,
        Exists,
        GroupNotFound,
        GroupExists,
        MembershipExists,
        MembershipNotFound,
        InvalidCredentials,
        LastAdmin,
        InvalidRole
    };
    UserError(Kind kind, const std::string& what) : std::runtime_error(what), kind_(kind) {}
    Kind kind() const { return kind_; }

private:
    Kind kind_;
};

enum class Role { Admin, Operator, Viewer };
const char* role_name(Role r);
Role parse_role(const std::string& s);  // throws UserError::InvalidRole
inline bool can_mutate_apps(Role r) { return r != Role::Viewer; }
inline bool is_admin(Role r) { return r == Role::Admin; }
void to_json(Json& j, const Role& v);
void from_json(const Json& j, Role& v);

struct UserRecord {
    std::string username;
    std::string password_hash;
    Role role = Role::Viewer;
    std::vector<std::string> groups;
};
struct GroupRecord {
    std::string name;
    std::vector<std::string> members;
};
void to_json(Json& j, const UserRecord& v);
void from_json(const Json& j, UserRecord& v);
void to_json(Json& j, const GroupRecord& v);
void from_json(const Json& j, GroupRecord& v);

struct UserStore {
    std::vector<UserRecord> users;
    std::vector<GroupRecord> groups;

    static UserStore load(const fs::path& path);
    void save(const fs::path& path) const;

    bool needs_first_boot_admin() const { return users.empty(); }
    const UserRecord* find(const std::string& username) const;
    Role authenticate(const std::string& username, const std::string& password) const;
    void add(const std::string& username, const std::string& password, Role role);
    void set_password(const std::string& username, const std::string& password);
    void set_role(const std::string& username, Role role);
    void remove(const std::string& username);
    void add_group(const std::string& name);
    void remove_group(const std::string& name);
    void add_member(const std::string& group, const std::string& username);
    void remove_member(const std::string& group, const std::string& username);

    static fs::path default_path(const fs::path& webconfig_dir) {
        return webconfig_dir / "config.db";
    }

private:
    UserRecord& require_user(const std::string& username);
    GroupRecord& require_group(const std::string& name);
    std::size_t admin_count() const;
};
void to_json(Json& j, const UserStore& v);
void from_json(const Json& j, UserStore& v);

}  // namespace wc
