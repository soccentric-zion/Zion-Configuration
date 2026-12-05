// Sysroot, store, audit, backup, users, schema, manifest.
#include <gtest/gtest.h>

#include <set>

#include "support.h"
#include "wc/audit.h"
#include "wc/backup.h"
#include "wc/crypto.h"
#include "wc/manifest.h"
#include "wc/schema.h"
#include "wc/sqlite.h"
#include "wc/store.h"
#include "wc/users.h"

using test::TempDir;
using wc::Config;

TEST(Sysroot, JoinStripsLeadingSlashForTempRoot) {
    EXPECT_EQ(wc::Sysroot("/tmp/fake").join("/etc/hostname"), "/tmp/fake/etc/hostname");
}
TEST(Sysroot, RealRootResolvesToAbsolutePaths) {
    EXPECT_EQ(wc::Sysroot().join("/etc/hostname"), "/etc/hostname");
}
TEST(Sysroot, RelativeGuestPathThrows) {
    EXPECT_THROW(wc::Sysroot("/tmp/fake").join("etc/hostname"), std::logic_error);
}

namespace {
wc::ConfigStore store_in(const TempDir& d) { return {d.sysroot(), wc::Schema::permissive()}; }

void set_version(const wc::ConfigStore& s, int version) {
    wc::sql::Connection conn(s.file_path());
    conn.exec("UPDATE config_state SET schema_version = " + std::to_string(version));
}
}  // namespace

TEST(Store, CommitAndLoadRoundTrip) {
    TempDir d;
    auto file = store_in(d).load();
    file.config.system.hostname = "zion-01";
    store_in(d).commit(file);
    EXPECT_EQ(store_in(d).load().config.system.hostname, "zion-01");
}

TEST(Store, RejectsOtherSchemaVersions) {
    TempDir d;
    const auto store = store_in(d);
    store.load();
    for (const auto& [version, kind] :
         {std::pair{0, wc::StoreError::Kind::Migration},
          std::pair{99, wc::StoreError::Kind::Version}}) {
        set_version(store, version);
        try {
            store.load();
            FAIL() << "version " << version << " accepted";
        } catch (const wc::StoreError& e) {
            EXPECT_EQ(e.kind(), kind);
        }
    }
}

TEST(Store, CommitReplacesTheRow) {
    TempDir d;
    const auto store = store_in(d);
    auto file = store.load();
    for (const char* name : {"first", "second"}) {
        file.config.system.hostname = name;
        store.commit(file);
    }
    wc::sql::Connection conn(d / "data/webconfig/config.db");
    auto st = conn.prepare("SELECT config_json FROM config_state WHERE id = 1");
    ASSERT_TRUE(st.step());
    EXPECT_TRUE(test::has(st.text(0), "second"));
}

TEST(Store, UpdatePersists) {
    TempDir d;
    const auto out = store_in(d).update([](Config& c) { c.system.hostname = "z"; });
    EXPECT_EQ(out.config.system.hostname, "z");
    EXPECT_EQ(store_in(d).load().config.system.hostname, "z");
}

TEST(Store, CommitKeepsPreviousStateAsBackup) {
    TempDir d;
    const auto store = store_in(d);
    auto file = store.load();
    EXPECT_FALSE(store.load_backup());
    file.config.system.hostname = "first";
    store.commit(file);
    ASSERT_TRUE(store.load_backup());
    EXPECT_FALSE(store.load_backup()->config.system.hostname);
    file.config.system.hostname = "second";
    store.commit(file);
    EXPECT_EQ(store.load_backup()->config.system.hostname, "first");
    file.config.system.hostname = "third";
    store.commit(file);
    EXPECT_EQ(store.load_backup()->config.system.hostname, "second");
    EXPECT_EQ(store.load().config.system.hostname, "third");
}

TEST(Store, ImportsLegacyJson) {
    TempDir d;
    test::put(d / "data/webconfig/config.json",
              R"({"schema_version":1,"config":{"system":{"hostname":"legacy"}}})");
    EXPECT_EQ(store_in(d).load().config.system.hostname, "legacy");
}

TEST(Audit, JsonLinesAndSqliteReadBack) {
    for (const char* name : {"audit.jsonl", "config.db"}) {
        TempDir d;
        const wc::AuditLog log(d / name, 1 << 20);
        log.append({"2026-07-21T10:00:00Z", "admin", "network.apply", "eth0"});
        log.append({"2026-07-21T10:01:00Z", "admin", "system.put", std::nullopt});
        const auto all = log.read_all();
        ASSERT_EQ(all.size(), 2u) << name;
        EXPECT_EQ(all[0].action, "network.apply");
        EXPECT_EQ(all[0].detail, "eth0");
        EXPECT_FALSE(all[1].detail);
    }
}

TEST(Audit, RotatesWhenOverBudget) {
    TempDir d;
    const wc::AuditLog log(d / "audit.jsonl", 300);
    for (int i = 0; i < 50; ++i)
        log.append({"2026-07-21T10:00:00Z", "admin", "act-" + std::to_string(i), std::nullopt});
    const auto len = wc::fs::file_size(log.path());
    EXPECT_LE(len, 300u);
    EXPECT_GT(len, 0u);
}

TEST(Backup, RoundTrip) {
    const std::string payload = R"({"system":{"hostname":"zion-01"}})";
    const auto env = wc::encrypt_backup(payload, "correct-horse-battery-staple");
    EXPECT_EQ(env.kdf, "argon2id");
    EXPECT_EQ(wc::decrypt_backup(env, "correct-horse-battery-staple"), payload);
}
TEST(Backup, WrongPassphraseFails) {
    const auto env = wc::encrypt_backup("sensitive", "the-right-passphrase");
    try {
        wc::decrypt_backup(env, "the-wrong-passphrase");
        FAIL();
    } catch (const wc::BackupError& e) {
        EXPECT_TRUE(test::has(e.what(), "decryption failed")) << e.what();
    }
}
TEST(Backup, FreshSaltAndNonceEachTime) {
    const auto a = wc::encrypt_backup("same", "pass");
    const auto b = wc::encrypt_backup("same", "pass");
    EXPECT_NE(a.ciphertext, b.ciphertext);
    EXPECT_NE(a.salt, b.salt);
    EXPECT_EQ(wc::decrypt_backup(a, "pass"), "same");
    EXPECT_EQ(wc::decrypt_backup(b, "pass"), "same");
}
TEST(Backup, TamperedCiphertextRejected) {
    auto env = wc::encrypt_backup("secret", "pass");
    env.ciphertext[0] = env.ciphertext[0] == 'A' ? 'B' : 'A';
    EXPECT_THROW(wc::decrypt_backup(env, "pass"), wc::BackupError);
}

TEST(Users, FirstBootWhenEmpty) { EXPECT_TRUE(wc::UserStore{}.needs_first_boot_admin()); }

TEST(Users, SaveLoadAuthenticate) {
    for (const char* name : {"users.json", "config.db"}) {
        TempDir d;
        wc::UserStore store;
        store.add("admin", "correct horse", wc::Role::Admin);
        store.add_group("operators");
        store.add_member("operators", "admin");
        store.save(d / name);
        const auto loaded = wc::UserStore::load(d / name);
        EXPECT_EQ(loaded.authenticate("admin", "correct horse"), wc::Role::Admin) << name;
        EXPECT_THROW(loaded.authenticate("admin", "wrong"), wc::UserError);
        EXPECT_THROW(loaded.authenticate("nobody", "x"), wc::UserError);
        EXPECT_EQ(loaded.groups.at(0).members, std::vector<std::string>{"admin"});
    }
}

namespace {
template <class F>
void expect_user_error(wc::UserError::Kind kind, F&& f) {
    try {
        f();
        ADD_FAILURE() << "no error";
    } catch (const wc::UserError& e) {
        EXPECT_EQ(e.kind(), kind) << e.what();
    }
}
}  // namespace

TEST(Users, CannotRemoveOrDemoteLastAdmin) {
    wc::UserStore store;
    store.add("admin", "pw", wc::Role::Admin);
    expect_user_error(wc::UserError::Kind::LastAdmin, [&] { store.remove("admin"); });
    expect_user_error(wc::UserError::Kind::LastAdmin,
                      [&] { store.set_role("admin", wc::Role::Viewer); });
}
TEST(Users, DuplicateRejected) {
    wc::UserStore store;
    store.add("u", "pw", wc::Role::Viewer);
    expect_user_error(wc::UserError::Kind::Exists,
                      [&] { store.add("u", "pw", wc::Role::Viewer); });
}
TEST(Users, GroupMembershipIsCleanedUp) {
    wc::UserStore store;
    store.add("admin", "pw", wc::Role::Admin);
    store.add("operator", "pw", wc::Role::Operator);
    store.add_group("maintainers");
    store.add_member("maintainers", "operator");
    EXPECT_EQ(store.groups[0].members, std::vector<std::string>{"operator"});
    EXPECT_EQ(store.users[1].groups, std::vector<std::string>{"maintainers"});
    store.remove_member("maintainers", "operator");
    EXPECT_TRUE(store.groups[0].members.empty());
    store.add_member("maintainers", "operator");
    store.remove("operator");
    EXPECT_TRUE(store.groups[0].members.empty());
    store.remove_group("maintainers");
    EXPECT_TRUE(store.groups.empty());
}
TEST(Users, RolePermissions) {
    EXPECT_TRUE(wc::can_mutate_apps(wc::Role::Admin) && wc::is_admin(wc::Role::Admin));
    EXPECT_TRUE(wc::can_mutate_apps(wc::Role::Operator) && !wc::is_admin(wc::Role::Operator));
    EXPECT_TRUE(!wc::can_mutate_apps(wc::Role::Viewer) && !wc::is_admin(wc::Role::Viewer));
}

TEST(Schema, PermissiveAndMissingDirAcceptDefaults) {
    EXPECT_NO_THROW(wc::Schema::permissive().validate(Config{}));
    EXPECT_NO_THROW(wc::Schema::load_dir("/no/such/dir/here").validate(Config{}));
}
TEST(Schema, ShippedMcuSchemaLoads) {
    const auto s = wc::Schema::load_dir(test::repo("schemas"));
    std::set<std::string> fields;
    std::string id;
    for (const auto& [stem, d] : s.descriptors()) {
        if (stem != "app-mcu-stm32") continue;
        id = d.id;
        for (const auto& g : d.groups)
            for (const auto& f : g.fields) fields.insert(f.id);
    }
    EXPECT_EQ(id, "app:mcu-stm32");
    EXPECT_TRUE(fields.count("heartbeat_interval_ms"));
    EXPECT_TRUE(fields.count("watchdog_timeout_ms"));
}
TEST(Schema, AppSchemaValidatesSettingsByStem) {
    TempDir d;
    test::put(d / "app-example.schema.json",
              R"({"id":"app:example","title":"Example app","validate":{"type":"object",
                  "required":["site_id"],"properties":{"site_id":{"type":"string"}}}})");
    const auto s = wc::Schema::load_dir(d.path());
    Config cfg;
    cfg.app_settings["app-example"] = wc::Json::object();
    EXPECT_THROW(s.validate(cfg), wc::SchemaError);
    cfg.app_settings["app-example"] = {{"site_id", "site-1"}};
    EXPECT_NO_THROW(s.validate(cfg));
}
TEST(Schema, TopLevelSchemaValidatesItsSection) {
    TempDir d;
    test::put(d / "system.schema.json",
              R"({"id":"system","title":"System","validate":{"type":"object",
                  "properties":{"hostname":{"type":"string","minLength":3}}}})");
    const auto s = wc::Schema::load_dir(d.path());
    Config cfg;
    cfg.system.hostname = "ab";
    EXPECT_THROW(s.validate(cfg), wc::SchemaError);
    cfg.system.hostname = "zion-01";
    EXPECT_NO_THROW(s.validate(cfg));
}
TEST(Schema, IgnoresOtherFiles) {
    TempDir d;
    test::put(d / "system.schema.json", R"({"id":"system","title":"System"})");
    test::put(d / "notes.json", R"({"not":"a schema"})");
    test::put(d / "README.txt", "ignore me");
    const auto s = wc::Schema::load_dir(d.path());
    ASSERT_EQ(s.descriptors().size(), 1u);
    EXPECT_EQ(s.descriptors()[0].first, "system");
}
TEST(Schema, UnsupportedKeywordsAreRefused) {
    EXPECT_THROW(wc::check_schema(wc::Json{{"$ref", "#/x"}}), wc::SchemaError);
}

namespace {
wc::BoardManifest zion_manifest() {
    return wc::parse_as<wc::BoardManifest>(
        wc::parse_json(test::slurp(test::repo("board-manifests/zion.json"))));
}
}  // namespace

TEST(Manifest, ParsesZion) {
    const auto m = zion_manifest();
    EXPECT_EQ(m.platform, "zion");
    EXPECT_FALSE(m.peripherals.empty());
}
TEST(Manifest, PolkitAllowlistMatchesServiceAllowlist) {
    const auto polkit = test::slurp(
        test::repo("meta-webconfig/recipes-core/webconfig/files/50-webconfigd.polkit.rules"));
    const std::string marker = "var allowed = [";
    const auto start = polkit.find(marker);
    ASSERT_NE(start, std::string::npos);
    const auto from = start + marker.size();
    const std::string body = polkit.substr(from, polkit.find(']', from) - from);
    std::set<std::string> allowed;
    for (auto a = body.find('"'); a != std::string::npos;) {
        const auto b = body.find('"', a + 1);
        allowed.insert(body.substr(a + 1, b - a - 1));
        a = body.find('"', b + 1);
    }
    const auto list = zion_manifest().service_allowlist;
    EXPECT_EQ(allowed, std::set<std::string>(list.begin(), list.end()));
}
TEST(Manifest, GenericYamlHasDefaults) {
    const auto m =
        wc::BoardManifest::load_yaml_path(test::repo("board-manifests/generic.yaml"));
    EXPECT_EQ(m.platform, "generic-linux");
    ASSERT_TRUE(m.config_defaults);
    EXPECT_TRUE(m.config_defaults->system.time.ntp_enabled);
}

TEST(Crypto, ArgonHashVerifies) {
    const auto h = wc::hash_password("pw");
    EXPECT_EQ(h.rfind("$argon2id$", 0), 0u);
    EXPECT_EQ(wc::verify_password("pw", h), wc::Verify::Ok);
    EXPECT_EQ(wc::verify_password("no", h), wc::Verify::Mismatch);
    EXPECT_EQ(wc::verify_password("pw", "garbage"), wc::Verify::BadHash);
}
