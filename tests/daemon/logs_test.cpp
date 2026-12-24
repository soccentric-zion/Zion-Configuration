// Logs through istate: reading, following and retention.
#include "harness.h"
#include "wc/yaml.h"

using test::Client;
using test::Harness;
using test::has;
using wc::Json;

namespace {

void relay(Harness& h, const std::string& tail) {
    h.istate.on_relay = [tail](const auto& in, auto& out) {
        out.set_ok(true);
        out.set_json_payload(
            in.command().op() == "tail"
                ? tail
                : R"([{"name":"journal-system","kind":"journal","level":"INFO"}])");
        return grpc::Status::OK;
    };
}

const char* kConfig = R"(
enabled: true
budget_bytes: 1000000
sources:
  - {name: journal-system, kind: journal, level: INFO, retention_files: 5}
  - {name: app, kind: app, path: /var/log/app.log, level: INFO}
)";

}  // namespace

TEST(Logs, TailIsFilteredAndLimited) {
    Harness h;
    const Client admin = h.boot_admin();
    relay(h, R"([{"source":"app","level":"DEBUG","message":"d","mono_ns":1000000},
                 {"source":"app","level":"WARNING","message":"w1","mono_ns":2000000},
                 {"source":"app","level":"ERROR","message":"e","mono_ns":3000000}])");
    auto r = h.send("GET", "/api/v1/logs?source=app&level=WARNING", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(r.json()["lines"].size(), 2u);
    EXPECT_EQ(r.json()["lines"][0],
              wc::parse_json(R"({"source":"app","level":"WARNING","message":"w1","uptime_ms":2})"));
    EXPECT_EQ(wc::parse_json(h.istate.relays.back().command().json_args())["sources"], "app");
    r = h.send("GET", "/api/v1/logs?limit=1&level=TRACE", admin);
    ASSERT_EQ(r.json()["lines"].size(), 1u);
    EXPECT_EQ(r.json()["lines"][0]["message"], "e");
    EXPECT_EQ(h.send("GET", "/api/v1/logs?level=LOUD", admin).status, 400);
    EXPECT_EQ(h.send("GET", "/api/v1/logs?limit=x", admin).status, 400);
    h.istate.stop();
    r = h.send("GET", "/api/v1/logs", admin);
    EXPECT_EQ(r.status, 503) << r.body;
}

TEST(Logs, FollowSendsLinesUntilTheBrowserLeaves) {
    Harness h;
    const Client admin = h.boot_admin();
    instr::logmanager::TailLine l;
    l.set_source("app");
    l.set_message("from app");
    l.set_level(instr::common::SEV_MAJOR);
    h.istate.logs = {l};
    h.istate.hold_logs = true;
    wcd::Request req;
    req.path = "/api/v1/logs/follow";
    req.query = "source=app&level=WARNING";
    EXPECT_EQ(h.app->handle(req).status, 401);
    req.cookies["id"] = admin.cookie.substr(3);
    const auto res = h.app->handle(req);
    ASSERT_TRUE(res.stream);
    std::vector<std::string> sent;
    res.stream([&](const std::string& chunk) {
        sent.push_back(chunk);
        return false;
    });
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_TRUE(has(sent[0], "event: line") && has(sent[0], "from app")) << sent[0];
    EXPECT_TRUE(has(sent[0], "\"ERROR\"")) << sent[0];
    ASSERT_EQ(h.istate.tails.size(), 1u);
    ASSERT_EQ(h.istate.tails[0].sources_size(), 1);
    EXPECT_EQ(h.istate.tails[0].sources(0), "app");
    EXPECT_EQ(h.istate.tails[0].min_level(), "WARNING");
    req.query = "level=LOUD";
    EXPECT_EQ(h.app->handle(req).status, 400);
    h.istate.stop();
    sent.clear();
    res.stream([&](const std::string& chunk) {
        sent.push_back(chunk);
        return true;
    });
    ASSERT_EQ(sent.size(), 1u);
    EXPECT_TRUE(has(sent[0], "event: failure")) << sent[0];
}

TEST(Logs, RetentionChangesKeepTheRestOfASource) {
    Harness h;
    h.istate.configs["logmanager"] = kConfig;
    const Client admin = h.boot_admin();
    auto r = h.send("GET", "/api/v1/logs/config", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["budget_bytes"], 1000000);
    EXPECT_FALSE(has(r.body, "/var/log/app.log"));
    r = h.send(
        "PUT", "/api/v1/logs/config", admin,
        Json{{"budget_bytes", 2000000}, {"sources", {{{"name", "app"}, {"retention_files", 9}}}}});
    ASSERT_EQ(r.status, 200) << r.body;
    ASSERT_EQ(h.istate.sets.back().daemon(), "logmanager");
    const Json sent = wc::parse_json(h.istate.sets.back().yaml());
    EXPECT_EQ(sent["budget_bytes"], 2000000);
    ASSERT_EQ(sent["sources"].size(), 2u);
    EXPECT_EQ(sent["sources"][1]["path"], "/var/log/app.log");
    EXPECT_EQ(sent["sources"][1]["retention_files"], 9);
    const auto count = h.istate.sets.size();
    for (const Json& bad :
         {Json{{"sources", {{{"name", "app"}, {"path", "/etc/shadow"}}}}},
          Json{{"sources", {{{"name", "new"}, {"level", "INFO"}}}}}, Json{{"enabled", false}}})
        EXPECT_EQ(h.send("PUT", "/api/v1/logs/config", admin, bad).status, 400) << bad;
    EXPECT_EQ(h.istate.sets.size(), count);
}

TEST(Logs, DiagnosticsCarryLogsOrTheReason) {
    Harness h;
    const Client admin = h.boot_admin();
    relay(h, R"([{"source":"app","level":"ERROR","message":"planted line","mono_ns":3000000}])");
    auto r = h.send("GET", "/api/v1/updates/diagnostics", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["logs"]["journal-system"][0]["message"], "planted line");
    h.istate.stop();
    r = h.send("GET", "/api/v1/updates/diagnostics", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(has(r.json()["logs"]["error"], "device service")) << r.body;
}
