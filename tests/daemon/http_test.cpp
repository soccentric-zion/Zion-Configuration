// The HTTP API end to end, without a socket.
#include <openssl/evp.h>
#include <sqlite3.h>
#include <sys/stat.h>

#include <atomic>
#include <thread>

#include "harness.h"
#include "tls.h"

using test::Client;
using test::Harness;
using test::has;
using wc::Json;

namespace {

const char* kPlainSystem =
    R"({"hostname":"zion-01","asset_tag":null,"time":{"timezone":null,"ntp_enabled":false,"manual_datetime":null},"ssh":{"sshd_enabled":false,"serial_getty_enabled":false,"authorized_keys":""},"ntp_servers":[]})";

Json system_with(Json time) {
    Json j = wc::parse_json(kPlainSystem);
    for (auto& [k, v] : time.items()) j["time"][k] = v;
    return j;
}

Json static_network() {
    return wc::parse_json(R"({"interfaces":[{"name":"eth0","enabled":true,"dhcp":false,
        "address":"192.168.1.50","prefix":24}],"wifi":[],"dns_servers":[],
        "confirm_window_secs":90,"ap_mode":{"enabled":false,"trigger":"no-config",
        "ssid":"unused","passphrase":"unused123"}})");
}

wc::Schema demo_schema(const std::string& fields) {
    test::TempDir d;
    test::put(d / "app-demo.schema.json",
              R"({"id":"app:demo","title":"Demo app","groups":[{"id":"main","title":"Main",)"
              R"("fields":[)" +
                  fields + "]}]}");
    return wc::Schema::load_dir(d.path());
}

void add_user(Harness& h, const Client& admin, const std::string& name, const std::string& role) {
    const auto r = h.send("POST", "/api/v1/system/users", admin,
                          Json{{"username", name}, {"password", "password1"}, {"role", role}});
    ASSERT_EQ(r.status, 200) << r.body;
}

void expect_get_ok(Harness& h, const Client& who, const std::vector<std::string>& paths) {
    for (const auto& p : paths) {
        const auto r = h.send("GET", p, who);
        EXPECT_EQ(r.status, 200) << p << ": " << r.body;
    }
}

class FailingSystemd : public wcd::Systemd {
public:
    wcd::UnitState status(const std::string& unit) override { fail(unit); }
    void start(const std::string& u) override { fail(u); }
    void stop(const std::string& u) override { fail(u); }
    void restart(const std::string& u) override { fail(u); }
    void enable(const std::string& u) override { fail(u); }
    void disable(const std::string& u) override { fail(u); }
    std::string journal_tail(const std::string&, std::size_t) override { return {}; }

private:
    [[noreturn]] static void fail(const std::string&) {
        throw wcd::SystemdError("simulated failure");
    }
};

std::pair<std::string, std::string> identity(const std::string& cn) {
    test::TempDir d;
    wcd::ensure_self_signed(d / "c.pem", d / "k.pem", cn);
    return {test::slurp(d / "c.pem"), test::slurp(d / "k.pem")};
}

}  // namespace

TEST(Static, FilesAreRevalidatedSoUpdatesNeverMixWithCachedModules) {
    Harness h;
    const auto r = h.send("GET", "/");
    ASSERT_EQ(r.status, 200);
    EXPECT_EQ(r.body, "<html>index</html>");
    ASSERT_TRUE(r.headers.count("cache-control"));
    EXPECT_EQ(r.headers.at("cache-control"), "no-cache");
}

TEST(Auth, FirstBootGateBlocksUntilAdminExists) {
    Harness h;
    auto r = h.send("GET", "/api/v1/auth/whoami");
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.json()["first_boot"], true);
    EXPECT_TRUE(r.json()["username"].is_null());
    EXPECT_EQ(h.send("GET", "/api/v1/system").status, 401);
    EXPECT_EQ(h.send("POST", "/api/v1/auth/login", {},
                     Json{{"username", "admin"}, {"password", "whatever1"}})
                  .status,
              503);
}

TEST(Auth, FirstBootCreatesAdminAndSecureSession) {
    Harness h;
    const auto first = h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body());
    ASSERT_EQ(first.status, 200) << first.body;
    const std::string set_cookie = first.headers.at("set-cookie");
    EXPECT_TRUE(has(set_cookie, "Secure")) << set_cookie;
    EXPECT_TRUE(has(set_cookie, "HttpOnly")) << set_cookie;
    const Client admin = h.session(first.cookie);

    bool found = false;
    for (const auto& e : wc::parse_json(h.audit(admin))) {
        if (e["action"] != "auth.first-boot") continue;
        found = true;
        EXPECT_EQ(e["ts"].get<std::string>().back(), 'Z');
    }
    EXPECT_TRUE(found);

    const auto who = h.send("GET", "/api/v1/auth/whoami", admin).json();
    EXPECT_EQ(who["username"], "admin");
    EXPECT_EQ(who["role"], "admin");
    EXPECT_FALSE(admin.csrf.empty());
    EXPECT_EQ(h.send("GET", "/api/v1/system", admin).status, 200);
    EXPECT_EQ(h.send("PUT", "/api/v1/system", admin, kPlainSystem).status, 200);
    EXPECT_EQ(h.send("PUT", "/api/v1/system", Client{admin.cookie, ""}, kPlainSystem).status, 400)
        << "mutation without CSRF token";
}

TEST(Auth, NothingIsServedOverPlainHttp) {
    Harness h;
    const Client admin = h.boot_admin();
    for (const char* path : {"/", "/api/v1/auth/whoami", "/api/v1/auth/login", "/api/v1/system"}) {
        wcd::Request req;
        req.path = path;
        req.secure = false;
        req.cookies["id"] = admin.cookie.substr(3);
        const auto res = h.app->handle(req);
        EXPECT_EQ(res.status, 403) << path;
        EXPECT_EQ(res.headers.count("strict-transport-security"), 0u) << path;
        EXPECT_EQ(res.headers.count("set-cookie"), 0u) << path;
    }
    EXPECT_EQ(h.send("GET", "/api/v1/system", admin).headers.count("strict-transport-security"),
              1u);
}

TEST(FirstBoot, NeedsTheSetupCode) {
    Harness h;
    const auto claim = [&](const Json& body) {
        return h.send("POST", "/api/v1/auth/first-boot", {}, body);
    };
    EXPECT_EQ(claim(Json{{"username", "admin"}, {"password", "password1"}}).status, 422);
    EXPECT_EQ(claim(test::claim_body("")).status, 403);
    const auto wrong = claim(test::claim_body("K7PXW3MNQB"));
    EXPECT_EQ(wrong.status, 403);
    EXPECT_TRUE(has(wrong.body, "3 tries left")) << wrong.body;
    EXPECT_FALSE(has(wrong.body, test::kSetupCode));
    EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami").json()["first_boot"], true);

    EXPECT_EQ(claim(test::claim_body()).status, 200);
    EXPECT_FALSE(wc::fs::exists(h.data("setup-code")));
    EXPECT_EQ(claim(test::claim_body()).status, 409);
}

TEST(FirstBoot, RefusedWithoutAUsableCodeFile) {
    Harness h;
    for (const char* content : {"", "\n", "short", "K7PXW3MNQ", "K7PXW3MN\\d"}) {
        test::put(h.data("setup-code"), content);
        EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami").json()["setup_code_available"], false);
        const auto r =
            h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body(wc::trim(content)));
        EXPECT_EQ(r.status, 503) << r.body;
        EXPECT_TRUE(has(r.body, "serial console")) << r.body;
    }
    wc::fs::remove(h.data("setup-code"));
    EXPECT_EQ(h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body("")).status, 503);
    EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami").json()["first_boot"], true);
}

TEST(FirstBoot, TryLimitSurvivesARestart) {
    Harness h;
    const auto attempt = [&](const std::string& code) {
        return h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body(code)).status;
    };
    const auto restart = [&](std::chrono::seconds pause) {
        h.app->state().setup_code =
            std::make_unique<wcd::SetupCode>(h.data("setup-code"), h.data("config.db"), pause);
    };
    const std::chrono::seconds minute(60);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(attempt("wrong-code-1"), 403);
    restart(minute);
    EXPECT_EQ(attempt("wrong-code-2"), 403);
    EXPECT_EQ(attempt("wrong-code-3"), 403);
    EXPECT_EQ(attempt(test::kSetupCode), 429) << "even the right code waits";
    restart(minute);
    EXPECT_EQ(attempt(test::kSetupCode), 429) << "a restart must not reopen the round";
    restart(std::chrono::seconds(0));
    EXPECT_EQ(attempt(test::kSetupCode), 200) << "the pause ends";
}

TEST(FirstBoot, ConcurrentClaimsHaveOneWinner) {
    Harness h;
    std::atomic<int> won{0}, conflict{0};
    std::vector<std::thread> threads;
    for (int i = 0; i < 8; ++i)
        threads.emplace_back([&, i] {
            const int status =
                h.send("POST", "/api/v1/auth/first-boot", {},
                       test::claim_body(test::kSetupCode, "admin" + std::to_string(i)))
                    .status;
            if (status == 200) ++won;
            if (status == 409) ++conflict;
        });
    for (auto& t : threads) t.join();
    EXPECT_EQ(won, 1);
    EXPECT_EQ(conflict, 7);
    EXPECT_EQ(h.app->state().load_users().users.size(), 1u);
}

TEST(FirstBoot, LeftoverCodeIsRemovedOnStart) {
    Harness h;
    h.boot_admin();
    test::put(h.data("setup-code"), "K7PXW3MNQA");
    wcd::build_state(h.dir.sysroot());
    EXPECT_FALSE(wc::fs::exists(h.data("setup-code")));
}

TEST(FirstBoot, DamagedCodeFileIsReplacedOnRestart) {
    Harness h;
    // What a power cut can leave: nothing, a part, or blocks of zeros.
    for (const std::string& left : {std::string(), std::string("K7PX"), std::string(11, '\0')}) {
        test::put(h.data("setup-code"), left);
        h.app->state().setup_code = std::move(wcd::build_state(h.dir.sysroot())->setup_code);
        const std::string code = wc::trim(test::slurp(h.data("setup-code")));
        EXPECT_EQ(code.size(), 10u);
        EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami").json()["setup_code_available"], true);
        EXPECT_NE(code, test::kSetupCode);
    }
    const std::string code = wc::trim(test::slurp(h.data("setup-code")));
    wcd::build_state(h.dir.sysroot());
    EXPECT_EQ(wc::trim(test::slurp(h.data("setup-code"))), code) << "a good code is kept";
    EXPECT_EQ(h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body(code)).status, 200);
}

TEST(FirstBoot, RenewNeverLeavesTheDeviceWithoutACode) {
    Harness h;
    // The new file cannot be written: the old code must still be there.
    wc::make_dirs(h.data("setup-code.new"));
    EXPECT_THROW(h.app->state().setup_code->renew(), std::system_error);
    EXPECT_EQ(wc::trim(test::slurp(h.data("setup-code"))), test::kSetupCode);
    wc::fs::remove(h.data("setup-code.new"));
    // A part left by a power cut does not get in the way.
    test::put(h.data("setup-code.new"), "K7");
    h.app->state().setup_code->renew();
    EXPECT_FALSE(wc::fs::exists(h.data("setup-code.new")));
    EXPECT_EQ(wc::trim(test::slurp(h.data("setup-code"))).size(), 10u);
}

TEST(FactoryReset, UsersStayWhenNoNewCodeCanBeWritten) {
    Harness h;
    const Client admin = h.boot_admin();
    wc::make_dirs(h.data("setup-code.new"));
    const auto r = h.send("POST", "/api/v1/system/factory-reset", admin,
                          Json{{"confirm", "RESET"}, {"mode", "settings+users"}});
    EXPECT_EQ(r.json()["factory_reset"], false) << r.body;
    EXPECT_EQ(h.app->state().load_users().users.size(), 1u);
}

TEST(FactoryReset, UserWipeIssuesANewSetupCode) {
    Harness h;
    const Client admin = h.boot_admin();
    ASSERT_EQ(h.send("POST", "/api/v1/system/factory-reset", admin,
                     Json{{"confirm", "RESET"}, {"mode", "settings+users"}})
                  .json()["factory_reset"],
              true);
    const std::string code = wc::trim(test::slurp(h.data("setup-code")));
    EXPECT_EQ(code.size(), 10u);
    EXPECT_NE(code, test::kSetupCode);
    struct stat st{};
    ASSERT_EQ(::stat(h.data("setup-code").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 0777u, 0600u);
    EXPECT_EQ(h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body()).status, 403);
    EXPECT_EQ(h.send("POST", "/api/v1/auth/first-boot", {}, test::claim_body(code)).status, 200);
}

TEST(Auth, ViewerAndOperatorRoles) {
    Harness h;
    const Client admin = h.boot_admin();
    add_user(h, admin, "watcher", "viewer");
    add_user(h, admin, "tech", "operator");

    const Client viewer = h.login("watcher");
    EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami", viewer).json()["role"], "viewer");
    EXPECT_EQ(h.send("GET", "/api/v1/system", viewer).status, 200);
    EXPECT_EQ(h.send("PUT", "/api/v1/system", viewer, kPlainSystem).status, 403);

    const Client op = h.login("tech");
    EXPECT_EQ(h.send("GET", "/api/v1/auth/whoami", op).json()["role"], "operator");
    const auto start = h.send("POST", "/api/v1/services/sshd.service/start", op);
    EXPECT_EQ(start.status, 200) << start.body;
    const auto reset = h.send("POST", "/api/v1/system/factory-reset", op,
                              Json{{"confirm", "RESET"}, {"mode", "settings"}});
    EXPECT_EQ(reset.status, 403) << reset.body;
}

TEST(System, TimeSourceValidation) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto status = [&](const Json& time) {
        return h.send("PUT", "/api/v1/system", admin, system_with(time)).status;
    };
    EXPECT_EQ(status({{"ntp_enabled", true}}), 200);
    EXPECT_EQ(status({{"ptp_enabled", true}, {"ptp_interface", "eth0"}}), 200);
    EXPECT_EQ(status({{"gps_enabled", true}, {"gps_device", "/dev/ttyUSB0"}}), 200);
    EXPECT_EQ(status({{"manual_datetime", "2026-01-02 03:04:05"}}), 200);
    EXPECT_EQ(status({{"ntp_enabled", true}, {"ptp_enabled", true}, {"ptp_interface", "eth0"}}),
              400);
    EXPECT_EQ(status({{"manual_datetime", "2026-01-02 03:04:05"}, {"ntp_enabled", true}}), 400);
    EXPECT_EQ(status({{"manual_datetime", "2026-01-02 03:04:05"},
                      {"ptp_enabled", true},
                      {"ptp_interface", "eth0"}}),
              400);
    EXPECT_EQ(status({{"ptp_enabled", true}}), 400);
    EXPECT_EQ(status({{"gps_enabled", true}}), 400);
}

TEST(Engine, ConfirmWindowExpiresOrIsConsumed) {
    test::TempDir dir;
    wcd::Engine engine(wc::ConfigStore(dir.sysroot(), wc::Schema::permissive()), dir.sysroot(), {},
                       wc::WifiRadio{});
    engine.set_pending({"networkd", 0, std::chrono::steady_clock::now()});
    EXPECT_TRUE(engine.tick_confirm());
    EXPECT_FALSE(engine.tick_confirm());
    engine.set_pending({"networkd", 600, std::chrono::steady_clock::now()});
    EXPECT_TRUE(engine.take_pending());
    EXPECT_FALSE(engine.tick_confirm());
}

TEST(Apps, SettingsPutRunsApplyHook) {
    Harness h(test::default_manifest(),
              demo_schema(R"({"id":"site_id","title":"Site ID","field_type":"string",)"
                          R"("apply_hook":{"kind":"restart","target":"demo.service"}})"));
    const Client admin = h.boot_admin();
    const auto r =
        h.send("PUT", "/api/v1/apps/app-demo/settings", admin, Json{{"site_id", "site-1"}});
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.body, R"({"site_id":"site-1"})");
    EXPECT_TRUE(has(h.audit(admin), "restart demo.service"));
}

TEST(Apps, SecretFieldNeverInBackupOrDiagnostics) {
    Harness h(test::default_manifest(),
              demo_schema(R"({"id":"api_token","title":"API Token","field_type":"secret"},)"
                          R"({"id":"site_id","title":"Site ID","field_type":"string"})"));
    const Client admin = h.boot_admin();
    const std::string secret = "sk-live-planted-secret-value";
    ASSERT_EQ(h.send("PUT", "/api/v1/apps/app-demo/settings", admin,
                     Json{{"api_token", secret}, {"site_id", "site-42"}})
                  .status,
              200);
    const auto backup = h.send("GET", "/api/v1/updates/backup", admin);
    ASSERT_EQ(backup.status, 200);
    EXPECT_FALSE(has(backup.body, secret));
    const Json demo = backup.json()["config"]["app_settings"]["app-demo"];
    EXPECT_EQ(demo["api_token"], "[redacted]");
    EXPECT_EQ(demo["site_id"], "site-42");
    const auto diag = h.send("GET", "/api/v1/updates/diagnostics", admin);
    ASSERT_EQ(diag.status, 200);
    EXPECT_FALSE(has(diag.body, secret));
}

TEST(Network, CellularPlaceholderIsKeptAndRedacted) {
    Harness h;
    const Client admin = h.boot_admin();
    const std::string pin = "planted-sim-pin-1234";
    const Json body = {
        {"interfaces", Json::array()},
        {"wifi", Json::array()},
        {"dns_servers", Json::array()},
        {"confirm_window_secs", 90},
        {"cellular_5g", {{"enabled", true}, {"modem", "/dev/cdc-wdm0"}, {"pin", pin}}}};
    const auto put = h.send("PUT", "/api/v1/network", admin, body);
    ASSERT_EQ(put.status, 200) << put.body;
    EXPECT_EQ(put.json()["cellular_5g"]["modem"], "/dev/cdc-wdm0");
    EXPECT_EQ(put.json()["cellular_5g"]["pin"], pin);
    const auto backup = h.send("GET", "/api/v1/updates/backup", admin);
    EXPECT_FALSE(has(backup.body, pin));
    EXPECT_EQ(backup.json()["config"]["network"]["cellular_5g"]["pin"], "[redacted]");
}

TEST(Network, ProvisionalStateSurfacesWhenLaterApplierFails) {
    Harness h;
    const Client admin = h.boot_admin();
    ASSERT_EQ(h.send("PUT", "/api/v1/network", admin, static_network()).status, 200);
    wc::make_dirs(h.dir / "etc/nftables.d/webconfig.nft");  // a directory where a file goes
    const auto r = h.send("POST", "/api/v1/network/apply", admin);
    EXPECT_EQ(r.status, 409) << r.body;
    EXPECT_TRUE(has(r.body, "rovisional")) << r.body;
    EXPECT_TRUE(has(r.body, "confirm_window_secs")) << r.body;
}

TEST(Network, ApplyThenConfirmOrRollback) {
    for (const bool confirm : {true, false}) {
        Harness h;
        const Client admin = h.boot_admin();
        ASSERT_EQ(h.send("PUT", "/api/v1/network", admin, static_network()).status, 200);
        const auto apply = h.send("POST", "/api/v1/network/apply", admin);
        ASSERT_EQ(apply.status, 200) << apply.body;
        EXPECT_EQ(apply.json()["provisional"], true);
        const auto unit = h.dir / "etc/systemd/network/10-eth0.network";
        EXPECT_TRUE(wc::fs::exists(unit));
        const auto r =
            h.send("POST", confirm ? "/api/v1/network/confirm" : "/api/v1/network/rollback", admin);
        EXPECT_EQ(r.status, 200) << r.body;
        if (confirm) {
            EXPECT_EQ(r.json()["confirmed"], true);
        }
        EXPECT_EQ(wc::fs::exists(unit), confirm);
    }
}

TEST(Network, ScanAndConnectivityTest) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto scan = h.send("GET", "/api/v1/network/scan", admin);
    ASSERT_EQ(scan.status, 200);
    EXPECT_TRUE(scan.json().empty()) << scan.body;
    auto test = h.send("POST", "/api/v1/network/connectivity-test", admin);
    ASSERT_EQ(test.status, 200) << test.body;
    Json v = test.json();
    EXPECT_TRUE(v.contains("gateway"));
    EXPECT_TRUE(v.contains("public"));
    EXPECT_TRUE(has(v["dns"]["detail"], "no global DNS override configured"));
    ASSERT_EQ(h.send("PUT", "/api/v1/network", admin,
                     Json{{"interfaces", Json::array()},
                          {"wifi", Json::array()},
                          {"dns_servers", {"9.9.9.9"}},
                          {"confirm_window_secs", 90}})
                  .status,
              200);
    v = h.send("POST", "/api/v1/network/connectivity-test", admin).json();
    EXPECT_TRUE(has(v["dns"]["detail"], "9.9.9.9"));
    EXPECT_TRUE(has(v["dns"]["detail"], "preference"));
}

TEST(System, PowerRootPasswordLastAdminAndGroups) {
    Harness h;
    const Client admin = h.boot_admin();
    EXPECT_EQ(h.send("POST", "/api/v1/system/reboot", admin).json()["rebooting"], true);
    EXPECT_EQ(h.send("POST", "/api/v1/system/shutdown", admin).json()["shutting_down"], true);
    const auto password = [&](const char* p) {
        return h.send("POST", "/api/v1/system/root-password", admin, Json{{"password", p}}).status;
    };
    EXPECT_EQ(password("short"), 400);
    EXPECT_EQ(password("long-enough\nattacker:pwned"), 400);
    EXPECT_EQ(password("a-real-root-password"), 200);

    EXPECT_EQ(h.send("DELETE", "/api/v1/system/users/admin", admin).status, 409);
    add_user(h, admin, "admin2", "admin");
    const auto del = h.send("DELETE", "/api/v1/system/users/admin", admin);
    EXPECT_EQ(del.status, 200) << del.body;

    const Client a2 = h.login("admin2");
    EXPECT_EQ(h.send("POST", "/api/v1/system/groups", a2, Json{{"name", "field-techs"}}).status,
              200);
    const std::string member = "/api/v1/system/groups/field-techs/members/admin2";
    EXPECT_EQ(h.send("PUT", member, a2).status, 200);
    bool found = false;
    for (const auto& g : h.send("GET", "/api/v1/system/groups", a2).json())
        if (g["name"] == "field-techs")
            for (const auto& m : g["members"]) found = found || m == "admin2";
    EXPECT_TRUE(found);
    EXPECT_EQ(h.send("DELETE", member, a2).status, 200);
    EXPECT_EQ(h.send("DELETE", "/api/v1/system/groups/field-techs", a2).status, 200);
}

TEST(Updates, UploadIsWrittenInstalledAndRemoved) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto bundle = h.data("uploads/test-bundle.raucb");
    test::put(bundle.string() + ".manifest.json",
              R"({"platform":"zion","variant":null,"version":"2.0.0","description":"test"})");
    const auto r = h.send("POST", "/api/v1/updates/upload?name=test-bundle", admin,
                          "fake rauc bundle contents", "application/octet-stream");
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["manifest"]["version"], "2.0.0");
    EXPECT_EQ(r.json()["reboot_to_apply"], true);
    EXPECT_TRUE(has(h.audit(admin), "updates.install"));
    EXPECT_FALSE(wc::fs::exists(bundle));
}

TEST(Updates, UploadHeaderCheckNeedsAdminAndBoundsSize) {
    Harness h;
    const Client admin = h.boot_admin();
    wcd::Request req;
    req.method = "POST";
    req.path = "/api/v1/updates/upload";
    auto anonymous = h.app->check_headers(req, 1024);
    ASSERT_TRUE(anonymous);
    EXPECT_EQ(anonymous->status, 401);
    req.cookies["id"] = admin.cookie.substr(3);
    req.headers["x-csrf-token"] = admin.csrf;
    EXPECT_FALSE(h.app->check_headers(req, 1024));
    auto huge = h.app->check_headers(req, wcd::kUploadLimit + 1);
    ASSERT_TRUE(huge);
    EXPECT_EQ(huge->status, 400);
}

TEST(Limits, OversizedBodyRejected) {
    Harness h;
    const Client admin = h.boot_admin();
    const std::string huge(3 * 1024 * 1024, 'x');
    wcd::Request req;
    req.method = "POST";
    req.path = "/api/v1/security/tls";
    const auto early = h.app->check_headers(req, huge.size());
    ASSERT_TRUE(early);
    EXPECT_EQ(early->status, 413);
    EXPECT_EQ(h.send("POST", "/api/v1/security/tls", admin, huge).status, 413);
}

TEST(Updates, ConfirmAndDiagnostics) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto r = h.send("POST", "/api/v1/updates/confirm", admin);
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.body, R"({"confirmed":true})");
    EXPECT_TRUE(has(h.audit(admin), "updates.confirm"));
    const auto diag = h.send("GET", "/api/v1/updates/diagnostics", admin);
    ASSERT_EQ(diag.status, 200);
    for (const char* k : {"journal", "network", "slots", "dmesg", "alert_history", "audit"})
        EXPECT_TRUE(diag.json().contains(k)) << k;
}

TEST(Updates, InstallOtaBackupRestore) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto bundle = h.dir / "staged.raucb";
    test::put(bundle, "fake bundle");
    test::put(bundle.string() + ".manifest.json",
              R"({"platform":"zion","variant":null,"version":"9.9.9","description":"t"})");
    auto r =
        h.send("POST", "/api/v1/updates/install", admin, Json{{"bundle_path", bundle.string()}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["manifest"]["version"], "9.9.9");
    EXPECT_EQ(h.send("GET", "/api/v1/updates/ota", admin).status, 200);
    r = h.send(
        "PUT", "/api/v1/updates/ota", admin,
        Json{
            {"enabled", true}, {"server_url", "https://ota.example/check"}, {"auto_apply", false}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["server_url"], "https://ota.example/check");
    r = h.send("GET", "/api/v1/updates/ota/check", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["checked"], true);
    EXPECT_TRUE(r.json()["update_available"].is_null());

    r = h.send("POST", "/api/v1/updates/backup", admin,
               Json{{"passphrase", "correct-horse-battery"}});
    ASSERT_EQ(r.status, 200) << r.body;
    const Json backup = r.json();
    EXPECT_EQ(backup["secrets_included"], true);
    ASSERT_TRUE(backup["encrypted"].is_object());
    r = h.send("POST", "/api/v1/updates/restore", admin,
               Json{{"encrypted", backup["encrypted"]}, {"passphrase", "correct-horse-battery"}});
    EXPECT_EQ(r.status, 200) << r.body;
    const Json plain = h.send("GET", "/api/v1/updates/backup?include_secrets=false", admin).json();
    r = h.send("POST", "/api/v1/updates/restore", admin,
               Json{{"schema_version", plain["schema_version"]}, {"config", plain["config"]}});
    EXPECT_EQ(r.status, 200) << r.body;
}

TEST(Alerts, DefaultPacksPushTargetsAndValidation) {
    Harness h;
    const Client admin = h.boot_admin();
    Json v = h.send("GET", "/api/v1/alerts", admin).json();
    std::string ids;
    for (const auto& r : v["default_rules"]) ids += r["id"].get<std::string>() + " ";
    EXPECT_TRUE(has(ids, "disk-full"));
    EXPECT_TRUE(has(ids, "watchdog-reset"));

    const Json rule = {{"id", "hot"},
                       {"enabled", true},
                       {"metric", "temp"},
                       {"comparison", ">"},
                       {"threshold", 85.0},
                       {"duration_secs", 60},
                       {"actions", {"ui", "webhook", "mqtt"}}};
    const Json good = {{"enabled", true},
                       {"rules", {rule}},
                       {"webhooks", {"https://hooks.example.com/alerts"}},
                       {"mqtt_event_topic", "soccentric/events"}};
    ASSERT_EQ(h.send("PUT", "/api/v1/alerts", admin, good).status, 200);
    v = h.send("GET", "/api/v1/alerts", admin).json();
    EXPECT_EQ(v["enabled"], true);
    EXPECT_EQ(v["mqtt_event_topic"], "soccentric/events");
    EXPECT_EQ(v["webhooks"][0], "https://hooks.example.com/alerts");
    EXPECT_EQ(v["rules"][0]["metric"], "temp");
    EXPECT_EQ(v["rules"][0]["actions"].size(), 3u);

    const auto rejected = [&](const std::function<void(Json&)>& change) {
        Json bad = good;
        change(bad);
        EXPECT_EQ(h.send("PUT", "/api/v1/alerts", admin, bad).status, 400) << bad.dump();
    };
    rejected([](Json& j) { j["rules"][0]["metric"] = ""; });
    rejected([](Json& j) { j["rules"].push_back(j["rules"][0]); });
    rejected([](Json& j) { j["rules"][0]["actions"] = {"email"}; });
    rejected([](Json& j) { j["webhooks"] = {"file:///etc/passwd"}; });
}

TEST(Security, TrustDistinguishesUnavailable) {
    Harness h;
    const Client admin = h.boot_admin();
    Json v = h.send("GET", "/api/v1/security/trust", admin).json();
    EXPECT_EQ(v["platform_status_available"], false);
    EXPECT_TRUE(v["update_signing_key_id"].is_null());
    EXPECT_TRUE(v["verity_status"].is_null());
    EXPECT_TRUE(v["encryption_status"].is_null());
    test::put(h.dir / "usr/share/webconfig/platform-status.json",
              R"({"update_signing_key_id":"key-42","verity_status":"verified",)"
              R"("encryption_status":"encrypted"})");
    v = h.send("GET", "/api/v1/security/trust", admin).json();
    EXPECT_EQ(v["platform_status_available"], true);
    EXPECT_EQ(v["update_signing_key_id"], "key-42");
    EXPECT_EQ(v["verity_status"], "verified");
    EXPECT_EQ(v["encryption_status"], "encrypted");
}

TEST(Security, CertStoreRoundTripAndValidation) {
    Harness h;
    const Client admin = h.boot_admin();
    Json body = {{"id", "ca-root"},
                 {"kind", "ca"},
                 {"subject", "CN=ca.example"},
                 {"not_after", "2026-08-23"},
                 {"pem", identity("ca.example").first}};
    auto r = h.send("POST", "/api/v1/security/certs", admin, body);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["id"], "ca-root");
    EXPECT_EQ(r.json()["kind"], "ca");
    EXPECT_TRUE(wc::fs::exists(h.data("certs/ca-root.pem")));
    EXPECT_TRUE(has(h.send("GET", "/api/v1/security/certs", admin).body, "ca-root"));

    for (const char* id : {"", "../etc", "ca/root", "ca root"}) {
        Json bad = body;
        bad["id"] = id;
        EXPECT_EQ(h.send("POST", "/api/v1/security/certs", admin, bad).status, 400) << id;
    }
    for (const char* date : {"2026/08/23", "soon", "2026-8-3"}) {
        Json bad = body;
        bad["not_after"] = date;
        EXPECT_EQ(h.send("POST", "/api/v1/security/certs", admin, bad).status, 400) << date;
    }
    for (const std::string& pem : {std::string("not a cert"), identity("x").second}) {
        Json bad = body;
        bad["pem"] = pem;
        EXPECT_EQ(h.send("POST", "/api/v1/security/certs", admin, bad).status, 400);
    }
    EXPECT_EQ(h.send("DELETE", "/api/v1/security/certs/ca-root", admin).status, 200);
    EXPECT_FALSE(wc::fs::exists(h.data("certs/ca-root.pem")));
    EXPECT_EQ(h.send("DELETE", "/api/v1/security/certs/nope", admin).status, 404);
}

TEST(Security, TlsIdentityReplacedAndMismatchRejected) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto [cert, key] = identity("customer.example");
    auto r = h.send("POST", "/api/v1/security/tls", admin, Json{{"cert", cert}, {"key", key}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["ok"], true);
    EXPECT_EQ(r.json()["restart_required"], true);
    EXPECT_EQ(test::slurp(h.data("cert.pem")), cert);
    EXPECT_EQ(test::slurp(h.data("key.pem")), key);
    struct stat st{};
    ASSERT_EQ(::stat(h.data("key.pem").c_str(), &st), 0);
    EXPECT_EQ(st.st_mode & 077u, 0u);
    EXPECT_EQ(h.send("POST", "/api/v1/security/tls", admin,
                     Json{{"cert", cert}, {"key", identity("other").second}})
                  .status,
              400);
    EXPECT_EQ(test::slurp(h.data("cert.pem")), cert);
    EXPECT_EQ(h.send("POST", "/api/v1/security/tls", admin, Json{{"cert", ""}, {"key", ""}}).status,
              400);
}

TEST(Security, PutApplyExposure) {
    Harness h;
    const Client admin = h.boot_admin();
    auto r =
        h.send("PUT", "/api/v1/security", admin,
               Json{{"session_idle_timeout_secs", 1200},
                    {"wireguard", {{"enabled", false}, {"port", 51820}, {"peers", Json::array()}}},
                    {"certificates", Json::array()}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["session_idle_timeout_secs"], 1200);
    r = h.send("POST", "/api/v1/security/apply", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["applied"][0], "wireguard");
    r = h.send("GET", "/api/v1/security/exposure", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(r.json().contains("per_interface"));
}

TEST(FactoryReset, WipesCertsAndAlertHistory) {
    Harness h;
    test::put(h.data("cert.pem"), "FAKE CERT PEM");
    test::put(h.data("key.pem"), "FAKE KEY PEM");
    test::put(h.data("certs/ca.pem"), "FAKE CA PEM");
    h.app->state().alert_history().record({"t=1", "hot", wc::AlertState::Fired, 90.0});
    const Client admin = h.boot_admin();
    ASSERT_EQ(h.send("POST", "/api/v1/system/factory-reset", admin,
                     Json{{"confirm", "RESET"}, {"mode", "settings"}})
                  .status,
              200);
    EXPECT_FALSE(wc::fs::exists(h.data("cert.pem")));
    EXPECT_FALSE(wc::fs::exists(h.data("key.pem")));
    EXPECT_FALSE(wc::fs::exists(h.data("certs")));
    sqlite3* db = nullptr;
    ASSERT_EQ(sqlite3_open(h.data("config.db").c_str(), &db), SQLITE_OK);
    sqlite3_stmt* q = nullptr;
    ASSERT_EQ(sqlite3_prepare_v2(db, "SELECT COUNT(*) FROM alert_history", -1, &q, nullptr),
              SQLITE_OK);
    ASSERT_EQ(sqlite3_step(q), SQLITE_ROW);
    EXPECT_EQ(sqlite3_column_int(q, 0), 0);
    sqlite3_finalize(q);
    sqlite3_close(db);
}

TEST(FactoryReset, ReportsPartialFailureOnBrokenDatabase) {
    Harness h;
    const Client admin = h.boot_admin();
    // Users share config.db, so the session exists before the file is broken.
    wc::fs::remove(h.data("config.db"));
    wc::make_dirs(h.data("config.db"));
    const auto r = h.send("POST", "/api/v1/system/factory-reset", admin,
                          Json{{"confirm", "RESET"}, {"mode", "settings"}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["factory_reset"], false);
    EXPECT_EQ(r.json()["partial"], true);
    EXPECT_TRUE(has(r.json()["errors"].dump(), "config.db")) << r.body;
}

TEST(Io, MonitoringLogsAndIoHappyPaths) {
    wc::BoardManifest m;
    m.platform = "zion";
    m.peripherals = {
        test::peripheral("can0", "can0", wc::IoKind::Can),
        test::peripheral("led0", "gpiochip1 line 7", wc::IoKind::Gpio, {{"direction", "out"}}),
        test::peripheral("0", "/dev/i2c-0", wc::IoKind::I2c)};
    m.service_allowlist = {"sshd.service"};
    Harness h(m);
    const Client admin = h.boot_admin();
    expect_get_ok(h, admin,
                  {"/api/v1/monitoring/vitals", "/api/v1/monitoring/emmc/mmcblk0",
                   "/api/v1/monitoring/tiles", "/api/v1/monitoring/telemetry"});
    auto r = h.send("PUT", "/api/v1/monitoring/telemetry", admin,
                    Json{{"enabled", false},
                         {"server_url", ""},
                         {"username", ""},
                         {"password", ""},
                         {"publish_interval_secs", 60},
                         {"include_diagnostics", false}});
    EXPECT_EQ(r.status, 200) << r.body;
    expect_get_ok(
        h, admin,
        {"/api/v1/logs", "/api/v1/logs/sources", "/api/v1/logs/config", "/api/v1/logs/download"});
    r = h.send("PUT", "/api/v1/logs/config", admin,
               Json{{"storage", "volatile"},
                    {"max_size_bytes", 10000000},
                    {"retention_days", 7},
                    {"remote_syslog", nullptr}});
    EXPECT_EQ(r.status, 200) << r.body;
    expect_get_ok(h, admin,
                  {"/api/v1/io", "/api/v1/io/usb", "/api/v1/io/pci", "/api/v1/io/i2c",
                   "/api/v1/io/spi", "/api/v1/io/platform-panel"});
    for (const char* p :
         {"/api/v1/io/i2c/scan?bus=0", "/api/v1/io/can/apply", "/api/v1/io/gpio/led0/toggle"}) {
        r = h.send("POST", p, admin);
        EXPECT_EQ(r.status, 200) << p << ": " << r.body;
    }
}

TEST(Io, McuFirmwareSignature) {
    EVP_PKEY* key = EVP_PKEY_Q_keygen(nullptr, nullptr, "ED25519");
    ASSERT_NE(key, nullptr);
    unsigned char pub[32];
    std::size_t publen = sizeof pub;
    ASSERT_EQ(EVP_PKEY_get_raw_public_key(key, pub, &publen), 1);
    const std::string firmware = "fake-stm32-firmware-image-bytes-v1";
    unsigned char sig[64];
    std::size_t siglen = sizeof sig;
    EVP_MD_CTX* ctx = EVP_MD_CTX_new();
    ASSERT_EQ(EVP_DigestSignInit(ctx, nullptr, nullptr, nullptr, key), 1);
    ASSERT_EQ(
        EVP_DigestSign(ctx, sig, &siglen, reinterpret_cast<const unsigned char*>(firmware.data()),
                       firmware.size()),
        1);
    EVP_MD_CTX_free(ctx);
    EVP_PKEY_free(key);
    const std::string sig_hex = wc::hex_encode(std::string(reinterpret_cast<char*>(sig), siglen));

    wc::BoardManifest m;
    m.platform = "zion";
    m.peripherals = {
        test::peripheral("mcu-stm32", "/dev/ttyACM0", wc::IoKind::Mcu,
                         {{"firmware_pubkey_ed25519",
                           wc::hex_encode(std::string(reinterpret_cast<char*>(pub), publen))}})};
    Harness h(m);
    const Client admin = h.boot_admin();
    const std::string good = "/api/v1/io/mcu/firmware?version=1.0.0&signature=" + sig_hex;
    const auto post = [&](const std::string& url, const std::string& body) {
        return h.send("POST", url, admin, body, "application/octet-stream");
    };
    EXPECT_EQ(post(good, "tampered-firmware-bytes-different").status, 400);
    EXPECT_EQ(post("/api/v1/io/mcu/firmware?version=1.0.0&signature=deadbeef", firmware).status,
              400);
    const auto r = post(good, firmware);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["flashed"], false);
    EXPECT_EQ(r.json()["bytes_written"], firmware.size());
    EXPECT_TRUE(has(r.json()["reason"], "simulated"));
    EXPECT_TRUE(wc::fs::exists(h.data("mcu-firmware/1.0.0.bin")));
}

TEST(Io, StaleIfMatchRejected) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto version = [&] {
        return h.send("GET", "/api/v1/io", admin).json()["io_version"].get<std::string>();
    };
    const std::string stale = version();
    Json body = wc::parse_json(R"({"serial":[],"serial_enabled":true,"can":[],
        "can_enabled":true,"gpio":[],"gpio_enabled":true,"cameras":[],
        "cameras_enabled":true,"mcu":null,"board_leds":{}})");
    ASSERT_EQ(h.send("PUT", "/api/v1/io", admin, body).status, 200);
    body["serial_enabled"] = false;
    const auto put = [&](const std::string& match) {
        return h.send("PUT", "/api/v1/io", admin, body, "application/json", {{"if-match", match}})
            .status;
    };
    EXPECT_EQ(put(stale), 409);
    EXPECT_EQ(put(version()), 200);
}

TEST(Io, SerialApplyAndConflicts) {
    Harness h;
    const Client admin = h.boot_admin();
    Json body = wc::parse_json(R"({"serial":[],"serial_enabled":true,"can":[],
        "can_enabled":true,"gpio":[],"gpio_enabled":true,"cameras":[],
        "cameras_enabled":true,"mcu":null,"board_leds":{}})");
    const auto port = [](const char* device, int baud, const char* owner) {
        return Json{{"device", device},
                    {"enabled", true},
                    {"baud", baud},
                    {"mode", "rs232"},
                    {"owner", owner}};
    };
    body["serial"] = {port("/dev/ttyTHS0", 115200, "customer")};
    ASSERT_EQ(h.send("PUT", "/api/v1/io", admin, body).status, 200);
    ASSERT_EQ(h.send("POST", "/api/v1/io/serial/apply", admin).status, 200);
    EXPECT_TRUE(wc::fs::exists(h.dir / "etc/systemd/system/webconfig-serial-ttyTHS0.service"));
    body["serial"] = {port("/dev/ttyTHS0", 115200, "console"),
                      port("/dev/ttyTHS0", 9600, "customer")};
    EXPECT_EQ(h.send("PUT", "/api/v1/io", admin, body).status, 409);
    body["serial"] = {port("/dev/ttyS9", 9600, "unassigned")};
    EXPECT_EQ(h.send("PUT", "/api/v1/io", admin, body).status, 400);
}

TEST(Services, VerbsReportRealFailure) {
    Harness h(test::default_manifest(), std::nullopt, std::make_unique<FailingSystemd>());
    const Client admin = h.boot_admin();
    for (const char* verb : {"start", "stop", "restart"})
        EXPECT_EQ(
            h.send("POST", std::string("/api/v1/services/sshd.service/") + verb, admin).status, 422)
            << verb;
    EXPECT_EQ(h.send("PUT", "/api/v1/services/sshd.service/enabled", admin, Json{{"enabled", true}})
                  .status,
              422);
    int failed = 0;
    for (const auto& e : wc::parse_json(h.audit(admin)))
        if (e["action"].get<std::string>().rfind("services.", 0) == 0 && e["detail"].is_string() &&
            has(e["detail"], "failed"))
            ++failed;
    EXPECT_EQ(failed, 4);
}

TEST(Events, RequireAuthEmitVitalsAndCapConnections) {
    Harness h;
    EXPECT_EQ(h.send("GET", "/api/v1/events").status, 401);
    const Client admin = h.boot_admin();
    wcd::Request req;
    req.path = "/api/v1/events";
    req.cookies["id"] = admin.cookie.substr(3);
    auto res = h.app->handle(req);
    EXPECT_EQ(res.status, 200);
    EXPECT_TRUE(res.event_stream);
    EXPECT_EQ(res.content_type, "text/event-stream");
    std::optional<std::string> cursor;
    EXPECT_TRUE(has(h.app->sse_tick(cursor), "event: vitals"));
    h.app->state().sse_connections = wcd::kMaxSseConnections;
    EXPECT_EQ(h.app->handle(req).status, 503);
    --h.app->state().sse_connections;
    EXPECT_EQ(h.app->handle(req).status, 200);
}

TEST(Bootstrap, UsesCompiledInManifestOnEmptyRoot) {
    test::TempDir dir;
    const auto state = wcd::build_state(dir.sysroot());
    EXPECT_EQ(state->manifest.platform, "zion");
}

TEST(Hq, PairPassesTheRequestToTheDeviceService) {
    Harness h;
    const Client admin = h.boot_admin();
    h.istate.on_pair = [](const instr::istate::PairHqRequest&, instr::istate::PairHqReply& out) {
        out.set_device_id("dev-1");
        return grpc::Status::OK;
    };
    const std::string ca = identity("private-ca").first;
    auto r = h.send(
        "POST", "/api/v1/hq/pair", admin,
        Json{{"endpoint", " hq.example.com "}, {"pairing_token", " tok-123\n"}, {"ca_pem", ca}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["device_id"], "dev-1");
    ASSERT_EQ(h.istate.pairings.size(), 1u);
    const auto& sent = h.istate.pairings[0];
    EXPECT_EQ(sent.endpoint(), "hq.example.com:50051");
    EXPECT_EQ(sent.pairing_token(), "tok-123");
    EXPECT_EQ(sent.ca_pem(), ca);
    EXPECT_EQ(sent.actor(), "admin");
    EXPECT_TRUE(has(h.audit(admin), "hq.pair"));
    EXPECT_FALSE(has(h.audit(admin), "tok-123")) << "the token must not be recorded";
}

TEST(Hq, PairReportsEveryErrorCode) {
    Harness h;
    const Client admin = h.boot_admin();
    const Json body = {{"endpoint", "10.0.0.2:443"}, {"pairing_token", "t"}, {"ca_pem", ""}};
    for (const char* code : {"unreachable", "tls", "token-invalid", "token-expired", "token-used",
                             "already-paired", "clock", "internal"}) {
        h.istate.on_pair = [code](const instr::istate::PairHqRequest&,
                                  instr::istate::PairHqReply& out) {
            out.set_ok(false);
            out.set_error_code(code);
            out.set_error("detail");
            return grpc::Status::OK;
        };
        const auto r = h.send("POST", "/api/v1/hq/pair", admin, body);
        EXPECT_EQ(r.status, 422);
        EXPECT_EQ(r.json()["error_code"], code);
        EXPECT_EQ(r.json()["error"], "detail");
        // The page explains each of them.
        EXPECT_TRUE(has(test::slurp(test::repo("frontend/pages/hq.js")),
                        "    '" + std::string(code) + "': '"))
            << code;
    }
}

TEST(Hq, PairRefusesBadInputBeforeTheDeviceServiceSeesIt) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto status = [&](const char* endpoint, const char* token, const char* ca) {
        return h
            .send("POST", "/api/v1/hq/pair", admin,
                  Json{{"endpoint", endpoint}, {"pairing_token", token}, {"ca_pem", ca}})
            .status;
    };
    for (const char* e : {"", "https://hq.example.com", "hq.example.com/x", "hq:0", "hq:65536",
                          "hq:", ":50051", "a b", "user@hq", "[::1", "fd00::1:x"})
        EXPECT_EQ(status(e, "t", ""), 400) << e;
    EXPECT_EQ(status("hq", " ", ""), 400);
    EXPECT_EQ(status("hq", "t", "not a certificate"), 400);
    EXPECT_TRUE(h.istate.pairings.empty());
    EXPECT_EQ(status("[fd00::1]:50051", "t", ""), 200);

    add_user(h, admin, "tech", "operator");
    const Client op = h.login("tech");
    EXPECT_EQ(h.send("POST", "/api/v1/hq/pair", op,
                     Json{{"endpoint", "hq"}, {"pairing_token", "t"}, {"ca_pem", ""}})
                  .status,
              403);
    EXPECT_EQ(h.send("POST", "/api/v1/hq/unpair", op).status, 403);
    EXPECT_EQ(h.istate.pairings.size(), 1u);
}

TEST(Hq, LinkStatusUnpairAndUnavailable) {
    Harness h;
    const Client admin = h.boot_admin();
    h.istate.hq.set_state("offline");
    h.istate.hq.set_endpoint("hq:50051");
    h.istate.hq.set_device_id("dev-1");
    h.istate.hq.set_last_error("timeout");
    h.istate.hq.set_last_online_unix_ms(1766500000000);
    h.istate.hq.set_spool_pending(42);
    h.istate.hq.set_config_revision(7);
    auto r = h.send("GET", "/api/v1/hq/link", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json(), wc::parse_json(R"({"state":"offline","endpoint":"hq:50051",
        "device_id":"dev-1","last_error":"timeout","last_online_unix_ms":1766500000000,
        "spool_pending":42,"config_revision":7})"));
    EXPECT_EQ(h.send("POST", "/api/v1/hq/unpair", admin).status, 200);
    EXPECT_EQ(h.send("GET", "/api/v1/hq/link", admin).json()["state"], "unpaired");
    h.istate.stop();
    r = h.send("GET", "/api/v1/hq/link", admin);
    EXPECT_EQ(r.status, 503) << r.body;
    EXPECT_EQ(h.send("GET", "/api/v1/hq/link").status, 401);
}
