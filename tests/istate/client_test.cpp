// The istate client against a real gRPC server on a Unix socket.
#include <gtest/gtest.h>
#include <openssl/evp.h>
#include <sys/stat.h>
#include <unistd.h>

#include <sstream>

#include "fake_istate.h"

namespace istate = instr::istate;
using test::FakeIstate;
using wc::IstateClient;
using wc::IstateError;
using Kind = wc::IstateError::Kind;

namespace {

template <class F>
IstateError caught(F&& f) {
    try {
        f();
    } catch (const IstateError& e) {
        return e;
    }
    ADD_FAILURE() << "expected an IstateError";
    return {Kind::Internal, ""};
}

std::string sha256_file(const wc::fs::path& p) {
    const std::string data = test::slurp(p);
    unsigned char digest[EVP_MAX_MD_SIZE];
    unsigned int n = 0;
    EVP_Digest(data.data(), data.size(), digest, &n, EVP_sha256(), nullptr);
    std::string out;
    for (unsigned int i = 0; i < n; ++i) {
        static const char* kHex = "0123456789abcdef";
        out += kHex[digest[i] >> 4];
        out += kHex[digest[i] & 15];
    }
    return out;
}

}  // namespace

// The files are Zion-Instrumentation's. `make check-protos` compares them with
// its master branch; this catches an edit made here.
TEST(Protos, AreUneditedCopies) {
    std::istringstream sums(test::slurp(test::repo("istate/proto/SHA256SUMS")));
    std::string sum, name;
    int count = 0;
    while (sums >> sum >> name) {
        EXPECT_EQ(sha256_file(test::repo("istate/proto/" + name)), sum) << name;
        ++count;
    }
    EXPECT_EQ(count, 5);
}

TEST(IstateClient, ReadsAndWrites) {
    FakeIstate hub;
    hub.info.set_hostname("zion-7");
    hub.configs["networkd"] = "enabled: true\n";
    IstateClient client(hub.socket());
    EXPECT_EQ(client.system_info().hostname(), "zion-7");
    EXPECT_EQ(client.get_config("networkd").yaml(), "enabled: true\n");
    EXPECT_TRUE(client.set_config("networkd", "enabled: false\n", "admin").ok());
    ASSERT_EQ(hub.sets.size(), 1u);
    EXPECT_EQ(hub.sets[0].origin(), instr::common::ORIGIN_LOCAL);
    EXPECT_EQ(hub.sets[0].actor(), "admin");
    EXPECT_FALSE(hub.sets[0].force());
    EXPECT_EQ(client.get_config("networkd").yaml(), "enabled: false\n");
}

TEST(IstateClient, RejectedPathsAndChangeIdReachTheCaller) {
    FakeIstate hub;
    hub.on_set = [](const auto&, istate::SetConfigReply& r) {
        r.set_ok(true);
        r.add_rejected_paths("dns.servers");
        r.set_change_id("c-1");
        r.set_confirm_within_s(60);
        return grpc::Status::OK;
    };
    IstateClient client(hub.socket());
    const auto r = client.set_config("networkd", "{}", "admin");
    EXPECT_EQ(r.rejected_paths(0), "dns.servers");
    EXPECT_EQ(r.change_id(), "c-1");
    EXPECT_EQ(r.confirm_within_s(), 60u);
    client.confirm_change("c-1", "admin");
    EXPECT_EQ(hub.confirms.at(0).change_id(), "c-1");
}

TEST(IstateClient, UnavailableIsQuickAndSaysWhy) {
    test::TempDir dir;
    const auto path = (dir / "configuration.sock").string();
    IstateClient client(path);
    const auto begin = std::chrono::steady_clock::now();
    auto e = caught([&] { client.system_info(); });
    EXPECT_EQ(e.kind(), Kind::Unavailable);
    EXPECT_TRUE(test::has(e.what(), "device service unavailable")) << e.what();
    EXPECT_TRUE(test::has(e.what(), "does not exist")) << e.what();
    test::put(path, "");  // a leftover file nobody listens on
    e = caught([&] { client.system_info(); });
    EXPECT_EQ(e.kind(), Kind::Unavailable);
    EXPECT_TRUE(test::has(e.what(), "nothing answers")) << e.what();
    EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(2));
    if (::geteuid() == 0) return;  // root may open anything
    ASSERT_EQ(::chmod(path.c_str(), 0), 0);
    e = caught([&] { client.system_info(); });
    EXPECT_TRUE(test::has(e.what(), "no permission")) << e.what();
}

TEST(IstateClient, ReconnectsAfterARestart) {
    FakeIstate hub(false);
    IstateClient client(hub.socket());
    caught([&] { client.system_info(); });
    for (int i = 0; i < 3; ++i) {
        hub.start();
        EXPECT_NO_THROW(client.system_info()) << "start " << i;
        hub.stop();
        EXPECT_EQ(caught([&] { client.system_info(); }).kind(), Kind::Unavailable);
    }
}

TEST(IstateClient, DeadlineAndStatusCodes) {
    FakeIstate hub;
    IstateClient client(hub.socket());
    client.set_deadline(std::chrono::milliseconds(200));
    hub.before = [](const std::string& m) {
        if (m == "GetSystemInfo") std::this_thread::sleep_for(std::chrono::milliseconds(600));
        if (m == "SpokeControl") return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "bad");
        if (m == "UpdateAction") return grpc::Status(grpc::StatusCode::UNIMPLEMENTED, "");
        return grpc::Status::OK;
    };
    EXPECT_EQ(caught([&] { client.system_info(); }).kind(), Kind::Timeout);
    EXPECT_EQ(caught([&] { client.get_config("nope"); }).kind(), Kind::NotFound);
    EXPECT_EQ(caught([&] { client.spoke_control("x", "start", ""); }).kind(), Kind::Invalid);
    EXPECT_EQ(caught([&] { client.update_action("install", "", "a"); }).kind(), Kind::Unsupported);
}

TEST(IstateClient, UploadStreamsInBoundedChunks) {
    FakeIstate hub;
    hub.upload_reply.set_ok(true);
    hub.upload_reply.set_package_id("p1");
    IstateClient client(hub.socket());
    std::string data(1'500'000, '\0');
    for (std::size_t i = 0; i < data.size(); ++i) data[i] = static_cast<char>(i * 7);
    istate::UploadUpdateChunk header;
    header.set_filename("os.swu");
    header.set_size_bytes(data.size());
    header.set_actor("admin");
    std::size_t at = 0;
    const auto r = client.upload_update(header, [&](char* buf, std::size_t max) {
        const std::size_t n = std::min(max, data.size() - at);
        data.copy(buf, n, at);
        at += n;
        return n;
    });
    EXPECT_EQ(r.package_id(), "p1");
    EXPECT_EQ(hub.upload_header.filename(), "os.swu");
    EXPECT_EQ(hub.upload_header.size_bytes(), data.size());
    EXPECT_TRUE(hub.upload_header.data().empty());
    EXPECT_TRUE(hub.upload_data == data);
    EXPECT_LE(hub.upload_largest_chunk, 256u * 1024);
}

TEST(IstateClient, UploadReportsAnEarlyRefusalAndAReadFailure) {
    FakeIstate hub;
    hub.on_upload_chunk = [](std::size_t) {
        return grpc::Status(grpc::StatusCode::INVALID_ARGUMENT, "bad signature");
    };
    IstateClient client(hub.socket());
    std::size_t chunks = 0;
    const auto e = caught([&] {
        client.upload_update({}, [&](char* buf, std::size_t max) {
            std::fill(buf, buf + max, 'x');
            return ++chunks > 400 ? 0 : max;
        });
    });
    EXPECT_EQ(e.kind(), Kind::Invalid);
    EXPECT_STREQ(e.what(), "bad signature");
    EXPECT_LT(chunks, 400u) << "kept sending after the refusal";
    EXPECT_THROW(client.upload_update({},
                                      [](char*, std::size_t) -> std::size_t {
                                          throw std::runtime_error("disk read failed");
                                      }),
                 std::runtime_error);
}

TEST(IstateClient, LogStreamStopsOnRequestOnTimeAndAtTheEnd) {
    FakeIstate hub;
    for (const char* m : {"one", "two", "three"}) {
        instr::logmanager::TailLine l;
        l.set_source("app");
        l.set_message(m);
        hub.logs.push_back(l);
    }
    IstateClient client(hub.socket());
    std::vector<std::string> got;
    const auto keep = [&](const instr::logmanager::TailLine& l) {
        got.push_back(l.message());
        return true;
    };
    client.stream_logs({}, std::chrono::seconds(5), keep);
    EXPECT_EQ(got, (std::vector<std::string>{"one", "two", "three"}));

    hub.hold_logs = true;
    got.clear();
    client.stream_logs({}, std::chrono::milliseconds(300), keep);  // ends on time
    EXPECT_EQ(got.size(), 3u) << "keep-alives must not appear as lines";

    int seen = 0;
    client.stream_logs({}, std::chrono::seconds(30),
                       [&](const instr::logmanager::TailLine&) { return ++seen < 2; });
    EXPECT_EQ(seen, 2);
    client.stream_logs({}, std::chrono::seconds(30), keep, [] { return false; });
}
