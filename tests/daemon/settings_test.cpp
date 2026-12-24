// Device settings through istate: masking, field errors, confirmation.
#include "settings.h"

#include <spdlog/sinks/ostream_sink.h>
#include <spdlog/spdlog.h>

#include <atomic>
#include <sstream>
#include <thread>

#include "harness.h"
#include "wc/sqlite.h"
#include "wc/yaml.h"

using test::add_user;
using test::Client;
using test::Harness;
using test::has;
using wc::Json;

namespace {

const char* kDocument = R"(
enabled: true
log_level: INFO
confirm_window_s: 60
dns: {servers: [], search: []}
interfaces:
  - {name: end0, type: ethernet, metric: 100, ipv4: {method: dhcp}}
wifi:
  country: "NO"
  client:
    enabled: true
    networks:
      - {ssid: "1234", security: wpa, psk: "stored-psk-one"}
      - {ssid: Guest, security: open}
  access_point: {enabled: false, ssid: Setup, psk: "stored-psk-ap"}
firewall: {enabled: true, rules: []}
)";

void on_trial(Harness& h, const std::string& id = "chg-1", unsigned window = 60) {
    h.istate.on_set = [id, window](const auto&, test::istate::SetConfigReply& out) {
        out.set_ok(true);
        out.set_change_id(id);
        out.set_confirm_within_s(window);
        return grpc::Status::OK;
    };
}

Json last_sent(Harness& h) {
    const std::lock_guard lock(h.istate.mu);
    return h.istate.sets.empty() ? Json() : wc::parse_json(h.istate.sets.back().yaml());
}

struct SettingsApi : ::testing::Test {
    SettingsApi() {
        h.istate.configs["networkd"] = kDocument;
        admin = h.boot_admin();
    }
    test::Reply put(const Json& patch) { return h.send("PUT", "/api/v1/settings", admin, patch); }
    Harness h;
    Client admin;
};

}  // namespace

TEST_F(SettingsApi, ReadsIstateWithoutSecretsOrInternals) {
    const auto r = h.send("GET", "/api/v1/settings", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    const Json s = r.json()["settings"];
    EXPECT_EQ(s["interfaces"][0]["name"], "end0");
    EXPECT_EQ(s["interfaces"][0]["metric"], 100);
    EXPECT_EQ(s["wifi"]["client"]["networks"][0]["ssid"], "1234") << "a quoted number is a string";
    EXPECT_EQ(s["wifi"]["client"]["networks"][0]["psk"], "********");
    EXPECT_FALSE(s["wifi"]["client"]["networks"][1].contains("psk"));
    EXPECT_EQ(s["wifi"]["access_point"]["psk"], "********");
    EXPECT_FALSE(s.contains("log_level"));
    EXPECT_FALSE(has(r.body, "stored-psk"));
    EXPECT_TRUE(r.json()["pending"].is_null());
}

TEST_F(SettingsApi, SendsOnlyTheChangedSectionAsJsonWithTheUserAsActor) {
    const Json patch = {{"dns", {{"servers", {"9.9.9.9"}}}}};
    const auto r = put(patch);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(r.json()["pending"].is_null());
    EXPECT_EQ(last_sent(h), patch);
    const std::lock_guard lock(h.istate.mu);
    EXPECT_EQ(h.istate.sets.back().daemon(), "networkd");
    EXPECT_EQ(h.istate.sets.back().actor(), "admin");
    EXPECT_FALSE(h.istate.sets.back().force());
}

TEST_F(SettingsApi, KeepsStoredSecretsTheBrowserNeverSaw) {
    const Json networks = {{{"ssid", "New"}, {"security", "wpa"}, {"psk", "a-new-secret"}},
                           {{"ssid", "1234"}, {"security", "wpa"}, {"psk", "********"}}};
    const auto r = put({{"wifi",
                         {{"client", {{"networks", networks}}},
                          {"access_point", {{"enabled", true}, {"psk", "********"}}}}}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_FALSE(has(r.body, "stored-psk"));
    const Json sent = last_sent(h)["wifi"];
    EXPECT_EQ(sent["client"]["networks"][0]["psk"], "a-new-secret");
    EXPECT_EQ(sent["client"]["networks"][1]["psk"], "stored-psk-one");
    EXPECT_EQ(sent["access_point"]["psk"], "stored-psk-ap");
    EXPECT_FALSE(has(h.audit(admin), "secret"));
    EXPECT_FALSE(has(h.audit(admin), "stored-psk"));
}

TEST_F(SettingsApi, AsksAgainForASecretItCannotMatch) {
    const Json networks = {{{"ssid", "Renamed"}, {"security", "wpa"}, {"psk", "********"}}};
    const auto r = put({{"wifi", {{"client", {{"networks", networks}}}}}});
    ASSERT_EQ(r.status, 400) << r.body;
    EXPECT_EQ(r.json()["fields"][0]["path"], "/wifi/client/networks/0/psk");
    const std::lock_guard lock(h.istate.mu);
    EXPECT_TRUE(h.istate.sets.empty());
}

TEST_F(SettingsApi, RefusalNamesTheFields) {
    h.istate.on_set = [](const auto&, test::istate::SetConfigReply& out) {
        out.set_error(
            "configuration rejected (networkd): [/interfaces/0/ipv4/addresses/0] 10.0.0.300/24 is "
            "not an IPv4 address with prefix length; [/wifi/country] a two letter country code is "
            "needed when Wi-Fi is on;");
        return grpc::Status::OK;
    };
    const auto r = put({{"interfaces", Json::array()}});
    ASSERT_EQ(r.status, 400) << r.body;
    const Json fields = r.json()["fields"];
    ASSERT_EQ(fields.size(), 2u) << r.body;
    EXPECT_EQ(fields[0]["path"], "/interfaces/0/ipv4/addresses/0");
    EXPECT_EQ(fields[0]["message"], "10.0.0.300/24 is not an IPv4 address with prefix length");
    EXPECT_EQ(fields[1]["path"], "/wifi/country");
    EXPECT_FALSE(has(h.audit(admin), "settings.put"));
}

TEST_F(SettingsApi, RejectedPathsAreReported) {
    h.istate.on_set = [](const auto&, test::istate::SetConfigReply& out) {
        out.set_ok(true);
        out.add_rejected_paths("interfaces");
        return grpc::Status::OK;
    };
    const auto r = put({{"interfaces", Json::array()}});
    ASSERT_EQ(r.status, 409) << r.body;
    EXPECT_EQ(r.json()["fields"][0]["path"], "interfaces");
}

TEST_F(SettingsApi, WireGuardKeepsPresharedKeysOfUnchangedPeers) {
    h.istate.configs["networkd"] = R"(
wireguard:
  - name: wg0
    addresses: [10.8.0.2/24]
    peers:
      - {public_key: PEER-A, preshared_key: stored-psk-wg, allowed_ips: [10.8.0.0/24]}
)";
    auto r = h.send("GET", "/api/v1/settings", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_FALSE(has(r.body, "stored-psk-wg"));
    Json tunnels = r.json()["settings"]["wireguard"];
    tunnels[0]["peers"].insert(tunnels[0]["peers"].begin(),
                               Json{{"public_key", "PEER-B"}, {"allowed_ips", {"10.8.1.0/24"}}});
    r = put({{"wireguard", tunnels}});
    ASSERT_EQ(r.status, 200) << r.body;
    const Json peers = last_sent(h)["wireguard"][0]["peers"];
    EXPECT_FALSE(peers[0].contains("preshared_key"));
    EXPECT_EQ(peers[1]["preshared_key"], "stored-psk-wg");
}

TEST_F(SettingsApi, StatusPassesOnKnownPartsOnly) {
    h.istate.on_relay = [](const auto& in, auto& out) {
        EXPECT_EQ(in.daemon(), "networkd");
        EXPECT_EQ(in.command().op(), "status");
        out.set_ok(true);
        out.set_json_payload(
            R"({"wireguard":[{"name":"wg0","public_key":"PUB"}],"internal":{"x":1}})");
        return grpc::Status::OK;
    };
    auto r = h.send("GET", "/api/v1/settings/status", admin);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["wireguard"][0]["public_key"], "PUB");
    EXPECT_FALSE(r.json().contains("internal"));
    h.istate.on_relay = [](const auto&, auto& out) {
        out.set_ok(false);
        out.set_message("daemon networkd not live");
        return grpc::Status::OK;
    };
    r = h.send("GET", "/api/v1/settings/status", admin);
    EXPECT_EQ(r.status, 503) << r.body;
}

TEST_F(SettingsApi, UnknownKeysAndRolesAreRefusedBeforeIstate) {
    EXPECT_EQ(put({{"log_level", "TRACE"}}).status, 400);
    EXPECT_EQ(put({{"remote_ssh_max_ttl_s", 1}}).status, 400);
    EXPECT_EQ(put(Json::object()).status, 400);
    EXPECT_EQ(put(Json::array()).status, 400);
    ASSERT_EQ(h.send("POST", "/api/v1/system/users", admin,
                     Json{{"username", "op"}, {"password", "password1"}, {"role", "operator"}})
                  .status,
              200);
    const Client op = h.login("op");
    EXPECT_EQ(h.send("PUT", "/api/v1/settings", op, Json{{"dns", Json::object()}}).status, 403);
    EXPECT_EQ(h.send("POST", "/api/v1/settings/confirm", op, Json{{"change_id", "x"}}).status, 403);
    const std::lock_guard lock(h.istate.mu);
    EXPECT_TRUE(h.istate.sets.empty());
    EXPECT_TRUE(h.istate.confirms.empty());
}

TEST_F(SettingsApi, ChangeOnTrialIsShownAndConfirmed) {
    on_trial(h);
    const auto r = put({{"interfaces", Json::array()}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["pending"]["change_id"], "chg-1");
    EXPECT_GT(r.json()["pending"]["seconds_left"], 55);
    // Another session, e.g. at the new address, sees it too.
    const Client again = h.login("admin");
    const Json seen = h.send("GET", "/api/v1/settings/pending", again).json()["pending"];
    EXPECT_EQ(seen["change_id"], "chg-1");

    int calls = 0;
    h.istate.on_confirm = [&](const auto&, test::common::Ack& out) {
        if (++calls > 1) return grpc::Status::OK;
        out.set_ok(false);
        out.set_code("unavailable");
        out.set_message("the change is still being applied");
        return grpc::Status::OK;
    };
    const auto confirm = [&] {
        return h.send("POST", "/api/v1/settings/confirm", again, Json{{"change_id", "chg-1"}});
    };
    const auto early = confirm();
    EXPECT_EQ(early.status, 503) << early.body;
    EXPECT_TRUE(has(early.body, "still being applied"));
    EXPECT_FALSE(h.send("GET", "/api/v1/settings/pending", admin).json()["pending"].is_null());
    EXPECT_EQ(confirm().status, 200);
    EXPECT_TRUE(h.send("GET", "/api/v1/settings/pending", admin).json()["pending"].is_null());
    EXPECT_TRUE(has(h.audit(admin), "settings.confirm"));
}

TEST_F(SettingsApi, ChangeOnTrialCanBeRevertedAtOnce) {
    on_trial(h);
    ASSERT_EQ(put({{"interfaces", Json::array()}}).status, 200);
    add_user(h, admin, "tech", "operator");
    const auto revert = [&](const Client& who) {
        return h.send("POST", "/api/v1/settings/revert", who, Json{{"change_id", "chg-1"}});
    };
    EXPECT_EQ(revert(h.login("tech")).status, 403);
    h.istate.on_revert = [](const auto&, test::common::Ack& out) {
        out.set_ok(false);
        out.set_message("no such change is waiting");
        return grpc::Status::OK;
    };
    const auto refused = revert(admin);
    EXPECT_EQ(refused.status, 409);
    EXPECT_TRUE(has(refused.body, "no such change")) << refused.body;
    EXPECT_FALSE(h.send("GET", "/api/v1/settings/pending", admin).json()["pending"].is_null());
    h.istate.on_revert = nullptr;
    EXPECT_EQ(revert(admin).status, 200);
    EXPECT_TRUE(h.send("GET", "/api/v1/settings/pending", admin).json()["pending"].is_null());
    EXPECT_TRUE(has(h.audit(admin), "settings.revert"));
    const std::lock_guard lock(h.istate.mu);
    ASSERT_EQ(h.istate.reverts.size(), 2u);
    EXPECT_EQ(h.istate.reverts[1].change_id(), "chg-1");
    EXPECT_EQ(h.istate.reverts[1].actor(), "admin");
}

// The secrets stay out of everything a browser, a log or a file can show.
TEST_F(SettingsApi, SecretsLeaveTheDaemonOnlyTowardsIstate) {
    std::ostringstream log;
    const auto before = spdlog::default_logger();
    spdlog::set_default_logger(std::make_shared<spdlog::logger>(
        "test", std::make_shared<spdlog::sinks::ostream_sink_mt>(log)));
    spdlog::set_level(spdlog::level::trace);
    h.istate.configs["networkd"] =
        std::string(kDocument) +
        "wireguard: [{name: wg0, private_key: stored-psk-own, peers: [{public_key: PUB,"
        " preshared_key: stored-psk-peer}]}]\n";
    add_user(h, admin, "tech", "operator");
    add_user(h, admin, "guest", "viewer");
    for (const Client& who : {admin, h.login("tech"), h.login("guest")})
        for (const char* path : {"/settings", "/settings/status", "/settings/pending", "/system",
                                 "/network", "/updates/backup", "/updates/diagnostics", "/logs",
                                 "/logs/audit", "/hq/link", "/alerts"}) {
            const auto r = h.send("GET", std::string("/api/v1") + path, who);
            EXPECT_FALSE(has(r.body, "stored-psk")) << path;
        }
    const auto read = h.send("GET", "/api/v1/settings", h.login("guest"));
    EXPECT_EQ(read.json()["settings"]["wireguard"][0]["peers"][0]["preshared_key"], "********");

    // Saved back unchanged: istate gets the stored values, never the mask.
    const Json shown = h.send("GET", "/api/v1/settings", admin).json()["settings"];
    ASSERT_EQ(put({{"wifi", shown["wifi"]}}).status, 200);
    EXPECT_EQ(last_sent(h)["wifi"]["client"]["networks"][0]["psk"], "stored-psk-one");
    EXPECT_FALSE(has(last_sent(h).dump(), "****"));

    // Refused, or not readable at all: the message must not quote the document.
    h.istate.on_set = [](const auto&, test::istate::SetConfigReply& out) {
        out.set_ok(false);
        out.set_error("[/wifi/client/networks/0/ssid] is empty");
        return grpc::Status::OK;
    };
    EXPECT_FALSE(has(put({{"wifi", shown["wifi"]}}).body, "stored-psk"));
    h.istate.configs["networkd"] = "wifi: {client: {psk: stored-psk-one\n  \"stored-psk-two: [";
    const auto broken = h.send("GET", "/api/v1/settings", admin);
    EXPECT_EQ(broken.status, 502);
    EXPECT_FALSE(has(broken.body, "stored-psk")) << broken.body;

    EXPECT_FALSE(has(h.audit(admin), "stored-psk"));
    spdlog::set_default_logger(before);
    EXPECT_FALSE(log.str().empty());
    EXPECT_FALSE(has(log.str(), "stored-psk")) << log.str();
}

TEST_F(SettingsApi, LateConfirmationIsAnErrorAndTheTrialEnds) {
    on_trial(h, "chg-2", 0);
    ASSERT_EQ(put({{"dns", Json::object()}}).status, 200);
    EXPECT_TRUE(h.send("GET", "/api/v1/settings/pending", admin).json()["pending"].is_null());
    h.istate.on_confirm = [](const auto&, test::common::Ack& out) {
        out.set_ok(false);
        out.set_code("not_found");
        out.set_message("no such change");
        return grpc::Status::OK;
    };
    EXPECT_EQ(
        h.send("POST", "/api/v1/settings/confirm", admin, Json{{"change_id", "chg-2"}}).status,
        409);
}

// istate stores a setting before the device applies it: the reply must not
// look like success until that is done.
TEST_F(SettingsApi, SlowApplierIsWaitedForAndThenReportedAsUnfinished) {
    std::atomic<int> reads{0};
    int applied_after = 3;
    h.istate.on_get = [&](const auto&, test::istate::ConfigSnapshot& out) {
        out.set_apply_state(++reads < applied_after ? "applying" : "applied");
        return grpc::Status::OK;
    };
    const Json host = {{"hostname", "line-3"}};
    auto r = put(host);
    EXPECT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["apply"]["state"], "applied");
    EXPECT_GE(reads, 3);

    applied_after = 1000000;
    r = put(host);
    EXPECT_EQ(r.status, 202) << r.body;
    EXPECT_EQ(r.json()["apply"]["state"], "applying");
    EXPECT_TRUE(has(h.audit(admin), "hostname (stored, applying)"));
    applied_after = 0;
    r = h.send("GET", "/api/v1/settings/pending", admin);
    EXPECT_EQ(r.json()["apply"]["state"], "applied");
}

TEST_F(SettingsApi, FailedApplierIsAnErrorWithTheReason) {
    h.istate.on_get = [](const auto&, test::istate::ConfigSnapshot& out) {
        out.set_apply_state("failed");
        out.set_apply_error("the host name could not be set: timed out");
        return grpc::Status::OK;
    };
    auto r = put({{"hostname", "line-3"}});
    EXPECT_EQ(r.status, 502) << r.body;
    EXPECT_TRUE(has(r.body, "stored, but not all of them are in effect")) << r.body;
    EXPECT_TRUE(has(r.body, "the host name could not be set: timed out")) << r.body;
    EXPECT_TRUE(has(h.audit(admin), "hostname (stored, failed)"));
    // Still said when the page is opened later.
    r = h.send("GET", "/api/v1/settings", admin);
    EXPECT_EQ(r.status, 200);
    EXPECT_EQ(r.json()["apply"]["state"], "failed");

    // No answer, a daemon that is not running, and an istate that does not tell.
    for (const char* state : {"waiting", ""}) {
        h.istate.on_get = [state](const auto&, test::istate::ConfigSnapshot& out) {
            out.set_apply_state(state);
            return grpc::Status::OK;
        };
        r = put({{"hostname", "line-3"}});
        EXPECT_EQ(r.status, 202) << r.body;
        EXPECT_EQ(r.json()["apply"]["state"], *state ? state : "unknown");
    }
    h.istate.before = [](const std::string& m) {
        return m == "SetConfig" ? grpc::Status(grpc::StatusCode::DEADLINE_EXCEEDED, "")
                                : grpc::Status::OK;
    };
    r = put({{"hostname", "line-3"}});
    EXPECT_EQ(r.status, 504);
    EXPECT_TRUE(has(r.body, "not known whether")) << r.body;
}

TEST_F(SettingsApi, NetworkChangeThatCannotBeAppliedEndsTheTrialWithTheReason) {
    on_trial(h);
    auto r = put({{"interfaces", Json::array()}});
    ASSERT_EQ(r.status, 200);
    EXPECT_EQ(r.json()["apply"]["state"], "applying");
    EXPECT_TRUE(h.send("GET", "/api/v1/settings/pending", admin).json()["undone"].is_null());
    h.istate.on_get = [](const auto&, test::istate::ConfigSnapshot& out) {
        out.set_undone_change_id("chg-1");
        out.set_undone_reason("networkd could not apply it: no such device");
        return grpc::Status::OK;
    };
    const Json now = h.send("GET", "/api/v1/settings/pending", admin).json();
    EXPECT_TRUE(now["pending"].is_null());
    EXPECT_EQ(now["undone"]["change_id"], "chg-1");
    EXPECT_EQ(now["undone"]["reason"], "networkd could not apply it: no such device");
}

TEST_F(SettingsApi, FirstReadAfterBootWaitsForTheDeviceService) {
    h.istate.stop();
    h.app->state().istate->set_startup(std::chrono::seconds(60));
    // Pages that do not wait say that it is starting.
    test::Reply r;
    for (const char* path : {"/updates/backup", "/updates/status", "/system/info"}) {
        r = h.send("GET", std::string("/api/v1") + path, admin);
        EXPECT_EQ(r.status, 503) << path;
        EXPECT_EQ(r.json()["error_code"], "starting") << r.body;
    }
    std::thread late([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(2500));
        h.istate.start();
    });
    r = h.send("GET", "/api/v1/settings", admin);
    late.join();
    EXPECT_EQ(r.status, 200) << r.body;
    // Once it was there, its absence is a fault again, said at once.
    h.istate.stop();
    r = h.send("GET", "/api/v1/settings", admin);
    EXPECT_EQ(r.status, 503);
    EXPECT_FALSE(r.json().contains("error_code")) << r.body;
}

TEST_F(SettingsApi, AbsentDeviceServiceIsSaidPlainly) {
    h.istate.stop();
    for (const auto& r : {h.send("GET", "/api/v1/settings", admin), put({{"dns", Json::object()}}),
                          h.send("GET", "/api/v1/updates/backup", admin)}) {
        EXPECT_EQ(r.status, 503) << r.body;
        EXPECT_TRUE(has(r.body, "device service unavailable")) << r.body;
    }
    // The UI's own pages keep working, and so does the live network state.
    EXPECT_EQ(h.send("GET", "/api/v1/alerts", admin).status, 200);
    EXPECT_EQ(h.send("GET", "/api/v1/network", admin).status, 200);
}

TEST_F(SettingsApi, UnreadableDocumentIsNotShownAsEmpty) {
    for (const char* bad : {"[1, 2]", "a: [", ""}) {
        h.istate.configs["networkd"] = bad;
        EXPECT_EQ(h.send("GET", "/api/v1/settings", admin).status, 502) << bad;
    }
}

TEST_F(SettingsApi, PlainBackupHidesSecretsAndRestoresWhatItCan) {
    const auto backup = h.send("GET", "/api/v1/updates/backup", admin);
    ASSERT_EQ(backup.status, 200) << backup.body;
    EXPECT_FALSE(has(backup.body, "stored-psk"));
    Json content = backup.json();
    EXPECT_EQ(content["device"]["interfaces"][0]["name"], "end0");
    // On a device that no longer knows the keys.
    h.istate.configs["networkd"] = "{interfaces: []}";
    on_trial(h);
    const auto r = h.send("POST", "/api/v1/updates/restore", admin, content);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["pending"]["change_id"], "chg-1");
    EXPECT_EQ(r.json()["skipped"].size(), 2u) << r.body;
    const Json sent = last_sent(h);
    EXPECT_EQ(sent["wifi"]["client"]["networks"].size(), 1u);
    EXPECT_EQ(sent["wifi"]["client"]["networks"][0]["ssid"], "Guest");
    EXPECT_EQ(sent["wifi"]["access_point"], (Json{{"enabled", false}}));
    EXPECT_FALSE(has(sent.dump(), "********"));
}

TEST_F(SettingsApi, EncryptedBackupCarriesTheSecrets) {
    const auto backup = h.send("POST", "/api/v1/updates/backup", admin,
                               Json{{"passphrase", "correct horse battery"}});
    ASSERT_EQ(backup.status, 200) << backup.body;
    EXPECT_FALSE(has(backup.body, "stored-psk"));
    h.istate.configs["networkd"] = "{interfaces: []}";
    const auto r = h.send(
        "POST", "/api/v1/updates/restore", admin,
        Json{{"encrypted", backup.json()["encrypted"]}, {"passphrase", "correct horse battery"}});
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_TRUE(r.json()["skipped"].empty());
    EXPECT_EQ(last_sent(h)["wifi"]["client"]["networks"][0]["psk"], "stored-psk-one");
}

TEST_F(SettingsApi, RestoreRefusedByIstateChangesNothing) {
    Json content = h.send("GET", "/api/v1/updates/backup", admin).json();
    content["config"]["alerts"]["webhooks"] = {"https://example.com/hook"};
    h.istate.on_set = [](const auto&, test::istate::SetConfigReply& out) {
        out.set_error("configuration rejected (networkd): [/dns] no;");
        return grpc::Status::OK;
    };
    EXPECT_EQ(h.send("POST", "/api/v1/updates/restore", admin, content).status, 400);
    EXPECT_TRUE(h.send("GET", "/api/v1/alerts", admin).json()["webhooks"].empty());
}

TEST_F(SettingsApi, RestoreOfAnOldBackupSaysWhatItIgnores) {
    const Json old = {{"schema_version", 1},
                      {"config", {{"network", {{"dns_servers", {"1.2.3.4"}}}}}}};
    const auto r = h.send("POST", "/api/v1/updates/restore", admin, old);
    ASSERT_EQ(r.status, 200) << r.body;
    EXPECT_EQ(r.json()["ignored"], (Json{"/network"}));
    const std::lock_guard lock(h.istate.mu);
    EXPECT_TRUE(h.istate.sets.empty());
}

TEST(Upgrade, OldDeviceSettingsAreRemovedNotApplied) {
    test::TempDir d;
    const std::string old =
        R"({"alerts":{"enabled":true,"webhooks":["https://example.com/a"],)"
        R"("mqtt_event_topic":"old/events","rules":[{"id":"hot","enabled":true,"metric":"temp",)"
        R"("comparison":">","threshold":80,"duration_secs":0,"actions":["ui","mqtt"]}]},)"
        R"("services":{"mqtt":{"enabled":true,"host":"broker","password":"old-planted-mqtt"}},)"
        R"("network":{"wifi":[{"ssid":"Old","psk":"old-planted-psk"}]},)"
        R"("security":{"session_idle_timeout_secs":1200,"wireguard":{"enabled":true}}})";
    wc::make_dirs(d.sysroot().webconfig_dir());
    test::put(d.sysroot().webconfig_dir() / "wireguard.key", "old-planted-psk");
    wc::ConfigStore(d.sysroot(), wc::Schema::permissive()).load();
    {
        wc::sql::Connection conn(d.sysroot().webconfig_dir() / "config.db");
        conn.prepare("UPDATE config_state SET config_json = ?1").bind(1, old).run();
        conn.exec("INSERT OR REPLACE INTO config_state_backup SELECT * FROM config_state");
    }
    const auto state = wcd::build_state(d.sysroot());
    EXPECT_EQ(state->engine->load().alerts.webhooks.size(), 1u);
    EXPECT_EQ(state->engine->load().security.session_idle_timeout_secs, 1200u);
    ASSERT_EQ(state->engine->load().alerts.rules.size(), 1u);
    EXPECT_EQ(state->engine->load().alerts.rules[0].actions, std::vector<std::string>{"ui"});
    bool audited = false;
    for (const auto& e : state->audit->read_all())
        audited =
            audited || (e.action == "upgrade.settings_removed" && has(*e.detail, "/network") &&
                        has(*e.detail, "/security/wireguard") && has(*e.detail, "/services/mqtt"));
    EXPECT_TRUE(audited);
    for (const auto& f : wc::fs::directory_iterator(d.sysroot().webconfig_dir()))
        if (f.is_regular_file()) {
            EXPECT_FALSE(has(test::slurp(f.path()), "old-planted")) << f.path();
        }
    // Once only.
    EXPECT_TRUE(state->engine->store.drop_moved().empty());
}

TEST(FieldErrors, Parsing) {
    const auto one = wcd::parse_field_errors("x: [] expected an object;");
    ASSERT_EQ(one.size(), 1u);
    EXPECT_EQ(one[0].path, "");
    EXPECT_EQ(one[0].message, "expected an object");
    const auto brackets = wcd::parse_field_errors("[/a] one of [1, 2]; [/b] no");
    ASSERT_EQ(brackets.size(), 2u);
    EXPECT_EQ(brackets[0].message, "one of [1, 2]");
    EXPECT_TRUE(wcd::parse_field_errors("disk full").empty());
    EXPECT_TRUE(wcd::parse_field_errors("[/unfinished").empty());
}
