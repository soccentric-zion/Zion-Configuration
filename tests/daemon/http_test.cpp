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

const char* kPlainSystem = R"({"asset_tag":"A-17"})";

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
              0u);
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
    const auto start = h.send("POST", "/api/v1/services/hardware/start", op);
    EXPECT_EQ(start.status, 200) << start.body;
    const auto reset = h.send("POST", "/api/v1/system/factory-reset", op,
                              Json{{"confirm", "RESET"}, {"mode", "settings"}});
    EXPECT_EQ(reset.status, 403) << reset.body;
}

TEST(System, InfoComesFromTheDeviceService) {
    Harness h;
    h.istate.info.set_hostname("zion-01");
    h.istate.info.set_serial("SN-1");
    h.istate.info.set_hw_revision("B");
    const Client admin = h.boot_admin();
    auto r = h.send("GET", "/api/v1/system/info", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["device"]["hostname"], "zion-01");
    EXPECT_EQ(r.json()["device"]["serial_number"], "SN-1");
    EXPECT_EQ(r.json()["device"]["hardware_revision"], "B");
    EXPECT_TRUE(r.json()["device_error"].is_null());
    h.istate.stop();
    r = h.send("GET", "/api/v1/system/info", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(r.json()["device"].is_null());
    EXPECT_TRUE(has(r.json()["device_error"], "device service")) << r.body;
}

TEST(FactoryReset, ResetsTheDeviceFirstAndSignsEverybodyOut) {
    Harness h;
    const Client admin = h.boot_admin();
    const Json body{{"confirm", "RESET"}, {"mode", "settings+users"}};
    h.istate.on_reset = [](const auto&, auto& out) {
        out.set_ok(false);
        out.set_message("read-only storage");
        return grpc::Status::OK;
    };
    auto r = h.send("POST", "/api/v1/system/factory-reset", admin, body);
    EXPECT_EQ(r.status, 409) << r.body;
    EXPECT_TRUE(has(r.body, "read-only storage"));
    EXPECT_EQ(h.app->state().load_users().users.size(), 1u);
    h.istate.on_reset = nullptr;
    r = h.send("POST", "/api/v1/system/factory-reset", admin, body);
    EXPECT_EQ(r.json()["factory_reset"], true) << r.body;
    ASSERT_EQ(h.istate.resets.size(), 2u);
    EXPECT_FALSE(h.istate.resets[1].factory());
    EXPECT_EQ(h.istate.resets[1].actor(), "admin");
    EXPECT_EQ(h.send("GET", "/api/v1/system", admin).status, 401);
}

TEST(Engine, ConfirmWindowExpiresOrIsConsumed) {
    test::TempDir dir;
    wcd::Engine engine(wc::ConfigStore(dir.sysroot(), wc::Schema::permissive()), dir.sysroot(), {});
    engine.set_pending({"networkd", 0, std::chrono::steady_clock::now()});
    EXPECT_TRUE(engine.tick_confirm());
    EXPECT_FALSE(engine.tick_confirm());
    engine.set_pending({"networkd", 600, std::chrono::steady_clock::now()});
    EXPECT_TRUE(engine.take_pending());
    EXPECT_FALSE(engine.tick_confirm());
}

TEST(Apps, SettingsAreStoredAndAudited) {
    Harness h(test::default_manifest(),
              demo_schema(R"({"id":"site_id","title":"Site ID","field_type":"string"})"));
    const Client admin = h.boot_admin();
    const auto r =
        h.send("PUT", "/api/v1/apps/app-demo/settings", admin, Json{{"site_id", "site-1"}});
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.body, R"({"site_id":"site-1"})");
    EXPECT_EQ(h.send("GET", "/api/v1/apps/app-demo/settings", admin).body, r.body);
    EXPECT_TRUE(has(h.audit(admin), "apps.settings.put"));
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

TEST(System, LastAdminAndGroups) {
    Harness h;
    const Client admin = h.boot_admin();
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

TEST(Updates, StatusIsWhatTheServiceReportsAndNeverInvented) {
    Harness h;
    const Client admin = h.boot_admin();
    auto& u = h.istate.updates;
    u.set_available(true);
    u.set_phase("writing-rootfs");
    u.set_percent(40);
    u.set_package_id("p1");
    auto* slot = u.add_slots();
    slot->set_name("B");
    slot->set_os_version("2.1.0");
    slot->set_health("trial");
    slot->set_running(true);
    auto r = h.send("GET", "/api/v1/updates/status", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json(), wc::parse_json(R"({"available":true,"error":"","phase":"writing-rootfs",
        "percent":40,"package_id":"p1","detail":"","slots":[{"name":"B","os_version":"2.1.0",
        "health":"trial","running":true,"next_boot":false}]})"));
    u.set_available(false);
    u.set_error("OTA agent unreachable");
    r = h.send("GET", "/api/v1/updates/status", admin);
    EXPECT_EQ(r.json()["available"], false);
    EXPECT_EQ(r.json()["error"], "OTA agent unreachable");
    EXPECT_TRUE(r.json()["slots"].empty());
    h.istate.stop();
    r = h.send("GET", "/api/v1/updates/status", admin);
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.json()["available"], false);
    EXPECT_FALSE(r.json()["error"].get<std::string>().empty());
    EXPECT_TRUE(r.json()["slots"].empty());
}

TEST(Updates, ActionsReachTheServiceAndReportRefusal) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto act = [&](const Client& who, const char* action) {
        return h.send("POST", "/api/v1/updates/action", who,
                      Json{{"action", action}, {"package_id", "p1"}});
    };
    for (const char* a : {"install", "cancel", "reboot", "confirm", "rollback", "discard"})
        EXPECT_EQ(act(admin, a).status, 200) << a;
    ASSERT_EQ(h.istate.update_actions.size(), 6u);
    EXPECT_EQ(h.istate.update_actions[0].action(), "install");
    EXPECT_EQ(h.istate.update_actions[0].package_id(), "p1");
    EXPECT_EQ(h.istate.update_actions[0].actor(), "admin");
    EXPECT_TRUE(has(h.audit(admin), "updates.rollback"));
    EXPECT_EQ(act(admin, "format").status, 400);
    add_user(h, admin, "tech", "operator");
    EXPECT_EQ(act(h.login("tech"), "install").status, 403);
    EXPECT_EQ(h.istate.update_actions.size(), 6u);
    h.istate.on_update_action = [](const instr::istate::UpdateActionRequest&,
                                   instr::common::Ack& out) {
        out.set_ok(false);
        out.set_message("slot is in trial");
        return grpc::Status::OK;
    };
    const auto r = act(admin, "install");
    EXPECT_EQ(r.status, 422);
    EXPECT_EQ(r.json()["error"], "slot is in trial");
}

namespace {

struct Uploader {
    Harness h;
    Client admin = h.boot_admin();
    std::string id;
    test::Reply start(std::size_t size) {
        const auto r = h.send("POST", "/api/v1/updates/upload", admin,
                              Json{{"filename", "os.swu"}, {"size_bytes", size}});
        if (r.status == 200) id = r.json()["upload_id"];
        return r;
    }
    test::Reply put(std::size_t offset, const std::string& piece) {
        return h.send("PUT", "/api/v1/updates/upload/" + id + "?offset=" + std::to_string(offset),
                      admin, piece, "application/octet-stream");
    }
    Json wait() {
        for (int i = 0; i < 500; ++i) {
            const Json j = h.send("GET", "/api/v1/updates/upload/" + id, admin).json();
            if (j["state"] == "done" || j["state"] == "failed") return j;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return {};
    }
};

}  // namespace

TEST(Updates, UploadStreamsPiecesToTheService) {
    Uploader u;
    u.h.istate.upload_reply.set_ok(true);
    u.h.istate.upload_reply.set_package_id("p1");
    u.h.istate.upload_reply.set_version("2.1.0");
    u.h.istate.upload_reply.set_signature_valid(true);
    u.h.istate.upload_reply.add_warnings("same version");
    std::string data;
    for (std::size_t i = 0; data.size() < 3 * wcd::kUploadPiece + 1000; ++i)
        data += std::to_string(i) + ",";
    const auto started = u.start(data.size());
    ASSERT_EQ(started.status, 200) << started.body;
    const std::size_t step = started.json()["piece_bytes"];
    for (std::size_t at = 0; at < data.size(); at += step) {
        const auto r = u.put(at, data.substr(at, step));
        ASSERT_EQ(r.status, 200) << r.body;
        EXPECT_EQ(u.put(at, data.substr(at, step)).status, 200) << "a repeated piece";
    }
    const Json done = u.wait();
    EXPECT_EQ(done["state"], "done") << done;
    EXPECT_EQ(done["package_id"], "p1");
    EXPECT_EQ(done["signature_valid"], true);
    EXPECT_EQ(done["compatible"], false);
    EXPECT_EQ(done["warnings"][0], "same version");
    EXPECT_TRUE(u.h.istate.upload_data == data);
    EXPECT_EQ(u.h.istate.upload_header.filename(), "os.swu");
    EXPECT_EQ(u.h.istate.upload_header.size_bytes(), data.size());
    EXPECT_EQ(u.h.istate.upload_header.actor(), "admin");
    EXPECT_FALSE(wc::fs::exists(u.h.data("uploads"))) << "nothing may be stored here";
}

TEST(Updates, UploadRefusalsAndCancel) {
    Uploader u;
    EXPECT_EQ(u.start(0).status, 400);
    EXPECT_EQ(u.h.send("POST", "/api/v1/updates/upload", u.admin,
                       Json{{"filename", "../x"}, {"size_bytes", 1}})
                  .status,
              400);
    ASSERT_EQ(u.start(100).status, 200);
    EXPECT_EQ(u.start(100).status, 409) << "one at a time";
    EXPECT_EQ(u.put(5, "x").status, 409);
    EXPECT_EQ(u.put(0, std::string(101, 'x')).status, 400);
    EXPECT_EQ(u.put(0, std::string(wcd::kUploadPiece + 1, 'x')).status, 413);
    EXPECT_EQ(u.h.send("PUT", "/api/v1/updates/upload/nope?offset=0", u.admin, "x").status, 404);
    EXPECT_EQ(u.h.send("PUT", "/api/v1/updates/upload/" + u.id + "?offset=0", {}, "x").status, 401);
    EXPECT_EQ(u.put(0, "0123456789").status, 200);
    EXPECT_EQ(u.h.send("DELETE", "/api/v1/updates/upload/" + u.id, u.admin).status, 200);
    EXPECT_EQ(u.wait()["error"], "the upload was cancelled");
    // The next one can start as soon as the old call has ended.
    int status = 0;
    for (int i = 0; i < 200 && status != 200; ++i) {
        status = u.start(4).status;
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    EXPECT_EQ(status, 200);
}

TEST(Updates, UploadStopsWhenTheServiceRefusesOrIsAway) {
    Uploader u;
    u.h.istate.on_upload_chunk = [](std::size_t) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "not enough staging space");
    };
    const std::string piece(wcd::kUploadPiece, 'x');
    ASSERT_EQ(u.start(100 * piece.size()).status, 200);
    std::size_t sent = 0;
    test::Reply r;
    do {
        r = u.put(sent * piece.size(), piece);
    } while (r.status == 200 && ++sent < 100);
    EXPECT_EQ(r.status, 422) << r.body;
    EXPECT_TRUE(has(r.body, "not enough staging space")) << r.body;
    EXPECT_LT(sent, 20u);
    u.h.istate.stop();
    ASSERT_EQ(u.start(10).status, 200);
    EXPECT_EQ(u.wait()["state"], "failed");
}

TEST(Updates, UploadEndsWhenTheBrowserGoesAway) {
    test::FakeIstate hub;
    wc::IstateClient client(hub.socket());
    wcd::UpdateUpload upload(client, std::chrono::seconds(1));
    const auto id = upload.start("os.swu", 100, "admin");
    upload.put(id, 0, "abc");
    std::this_thread::sleep_for(std::chrono::milliseconds(1500));
    EXPECT_EQ(upload.progress(id).state, wcd::UpdateUpload::State::Failed);
    EXPECT_NO_THROW(upload.start("os.swu", 100, "admin"));
}

TEST(Updates, Diagnostics) {
    Harness h;
    const Client admin = h.boot_admin();
    const auto diag = h.send("GET", "/api/v1/updates/diagnostics", admin);
    ASSERT_EQ(diag.status, 200);
    for (const char* k : {"journal", "network", "update", "dmesg", "alert_history", "audit"})
        EXPECT_TRUE(diag.json().contains(k)) << k;
}

TEST(Updates, OtaBackupRestore) {
    Harness h;
    const Client admin = h.boot_admin();
    EXPECT_EQ(h.send("GET", "/api/v1/updates/ota", admin).status, 200);
    auto r = h.send(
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

TEST(Security, Put) {
    Harness h;
    const Client admin = h.boot_admin();
    auto r = h.send("PUT", "/api/v1/security", admin,
                    Json{{"session_idle_timeout_secs", 1200}, {"certificates", Json::array()}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["session_idle_timeout_secs"], 1200);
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

TEST(Services, ListComesFromTheDeviceService) {
    Harness h;
    auto* s = h.istate.spokes.add_spokes();
    s->set_name("networkd");
    s->set_state("ready");
    s->set_live(true);
    s->set_build_version("1.2");
    const Client admin = h.boot_admin();
    auto r = h.send("GET", "/api/v1/services", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(
        r.json(),
        wc::parse_json(R"([{"name":"networkd","state":"ready","live":true,"version":"1.2"}])"));
    h.istate.stop();
    r = h.send("GET", "/api/v1/services", admin);
    EXPECT_EQ(r.status, 503) << r.body;
}

TEST(Services, VerbsReachIstateAndReportRealFailure) {
    Harness h;
    const Client admin = h.boot_admin();
    add_user(h, admin, "watcher", "viewer");
    const std::string base = "/api/v1/services/hardware/";
    EXPECT_EQ(h.send("POST", base + "stop", h.login("watcher")).status, 403);
    EXPECT_TRUE(h.istate.controls.empty());
    for (const char* verb : {"start", "stop", "restart"})
        EXPECT_EQ(h.send("POST", base + verb, admin).status, 200) << verb;
    ASSERT_EQ(h.istate.controls.size(), 3u);
    EXPECT_EQ(h.istate.controls[1].daemon(), "hardware");
    EXPECT_EQ(h.istate.controls[1].action(), "stop");
    h.istate.on_control = [](const auto&, auto& out) {
        out.set_ok(false);
        out.set_message("simulated failure");
        return grpc::Status::OK;
    };
    const auto r = h.send("POST", base + "restart", admin);
    EXPECT_EQ(r.status, 409);
    EXPECT_TRUE(has(r.body, "simulated failure"));
    EXPECT_TRUE(has(h.audit(admin), "hardware: failed (simulated failure)"));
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
