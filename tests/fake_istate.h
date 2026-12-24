// An istate that lives in the test process: a real gRPC server on a real Unix
// socket, with canned state. Fields may be changed between calls; set a hook
// to replace what a call does.
#pragma once
#include <grpcpp/server.h>
#include <grpcpp/server_builder.h>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "support.h"
#include "wc/istate.h"

namespace test {

namespace istate = instr::istate;
namespace common = instr::common;

class FakeIstate final : public istate::ConfigurationApi::Service {
public:
    explicit FakeIstate(bool started = true) {
        if (started) start();
    }
    ~FakeIstate() override { stop(); }

    void start() {
        wc::fs::remove(socket());
        grpc::ServerBuilder builder;
        builder.AddListeningPort("unix:" + socket(), grpc::InsecureServerCredentials());
        builder.RegisterService(this);
        server_ = builder.BuildAndStart();
        if (!server_) throw std::runtime_error("fake istate did not start");
    }
    void stop() {
        if (server_) server_->Shutdown(std::chrono::system_clock::now());
        server_.reset();
    }
    std::string socket() const { return (dir_ / "configuration.sock").string(); }

    // ---- state, guarded by mu ----
    std::mutex mu;
    istate::SystemInfo info;
    std::map<std::string, std::string> configs;  // daemon -> YAML
    std::vector<istate::SetConfigRequest> sets;
    std::vector<istate::SpokeControlRequest> controls;
    std::vector<istate::RelayRequest> relays;
    std::vector<istate::ResetRequest> resets;
    std::vector<istate::PowerRequest> powers;
    std::vector<istate::TailSpec> tails;
    bool has_power = true;  // false: an istate without the call
    std::vector<istate::ConfirmChangeRequest> confirms;
    std::vector<istate::ConfirmChangeRequest> reverts;
    std::vector<istate::PairHqRequest> pairings;
    std::vector<istate::UpdateActionRequest> update_actions;
    istate::SpokeStatusList spokes;
    istate::HqLinkStatus hq;
    istate::UpdateStatus updates;
    std::vector<instr::logmanager::TailLine> logs;
    bool hold_logs = false;  // keep the stream open with keep-alives after `logs`
    istate::UploadUpdateChunk upload_header;
    std::string upload_data;
    std::size_t upload_largest_chunk = 0;
    bool keep_upload = true;  // false: only count, for large packages

    // ---- hooks ----
    std::function<grpc::Status(const istate::SetConfigRequest&, istate::SetConfigReply&)> on_set;
    std::function<grpc::Status(const istate::SpokeControlRequest&, common::Ack&)> on_control;
    std::function<grpc::Status(const istate::RelayRequest&, common::Ack&)> on_relay;
    std::function<grpc::Status(const istate::ResetRequest&, common::Ack&)> on_reset;
    std::function<grpc::Status(const istate::PowerRequest&, common::Ack&)> on_power;
    // Changes the snapshot, e.g. its apply_state ("applied" by default).
    std::function<grpc::Status(const istate::GetConfigRequest&, istate::ConfigSnapshot&)> on_get;
    std::function<grpc::Status(const istate::ConfirmChangeRequest&, common::Ack&)> on_confirm;
    std::function<grpc::Status(const istate::ConfirmChangeRequest&, common::Ack&)> on_revert;
    std::function<grpc::Status(const istate::PairHqRequest&, istate::PairHqReply&)> on_pair;
    std::function<grpc::Status(const istate::UpdateActionRequest&, common::Ack&)> on_update_action;
    // Runs after every chunk; a failure refuses the rest of the upload.
    std::function<grpc::Status(std::size_t received)> on_upload_chunk;
    istate::UploadUpdateReply upload_reply;
    // Runs before every call, e.g. to delay or refuse it.
    std::function<grpc::Status(const std::string& method)> before;

private:
    using Ctx = grpc::ServerContext;
    using Status = grpc::Status;

    Status enter(const char* method) { return before ? before(method) : Status::OK; }
    template <class Req, class Reply>
    static Status run(const std::function<Status(const Req&, Reply&)>& hook, const Req& req,
                      Reply& reply) {
        return hook ? hook(req, reply) : Status::OK;
    }

    Status GetSystemInfo(Ctx*, const istate::SystemInfoRequest*, istate::SystemInfo* out) override {
        if (const Status s = enter("GetSystemInfo"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        *out = info;
        return Status::OK;
    }
    Status GetConfig(Ctx*, const istate::GetConfigRequest* in,
                     istate::ConfigSnapshot* out) override {
        if (const Status s = enter("GetConfig"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        const auto it = configs.find(in->daemon());
        if (it == configs.end()) return {grpc::StatusCode::NOT_FOUND, "no config " + in->daemon()};
        out->set_daemon(in->daemon());
        out->set_yaml(it->second);
        out->set_apply_state("applied");
        return run(on_get, *in, *out);
    }
    Status SetConfig(Ctx*, const istate::SetConfigRequest* in,
                     istate::SetConfigReply* out) override {
        if (const Status s = enter("SetConfig"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        sets.push_back(*in);
        if (on_set) return on_set(*in, *out);
        configs[in->daemon()] = in->yaml();
        out->set_ok(true);
        return Status::OK;
    }
    Status ConfirmChange(Ctx*, const istate::ConfirmChangeRequest* in, common::Ack* out) override {
        if (const Status s = enter("ConfirmChange"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        confirms.push_back(*in);
        out->set_ok(true);
        return run(on_confirm, *in, *out);
    }
    Status RevertChange(Ctx*, const istate::ConfirmChangeRequest* in, common::Ack* out) override {
        if (const Status s = enter("RevertChange"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        reverts.push_back(*in);
        out->set_ok(true);
        return run(on_revert, *in, *out);
    }
    Status ListSpokes(Ctx*, const istate::ListSpokesRequest*,
                      istate::SpokeStatusList* out) override {
        if (const Status s = enter("ListSpokes"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        *out = spokes;
        return Status::OK;
    }
    Status SpokeControl(Ctx*, const istate::SpokeControlRequest* in, common::Ack* out) override {
        if (const Status s = enter("SpokeControl"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        controls.push_back(*in);
        out->set_ok(true);
        return run(on_control, *in, *out);
    }
    Status RelayCommand(Ctx*, const istate::RelayRequest* in, common::Ack* out) override {
        if (const Status s = enter("RelayCommand"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        relays.push_back(*in);
        out->set_ok(true);
        return run(on_relay, *in, *out);
    }
    Status StreamLogs(Ctx* ctx, const istate::TailSpec* spec,
                      grpc::ServerWriter<instr::logmanager::TailLine>* writer) override {
        if (const Status s = enter("StreamLogs"); !s.ok()) return s;
        std::vector<instr::logmanager::TailLine> lines;
        bool hold = false;
        {
            const std::lock_guard lock(mu);
            lines = logs;
            tails.push_back(*spec);
            hold = hold_logs;
        }
        for (const auto& l : lines)
            if (!writer->Write(l)) return Status::OK;
        while (hold && !ctx->IsCancelled()) {
            if (!writer->Write({})) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        return Status::OK;
    }
    Status PairHq(Ctx*, const istate::PairHqRequest* in, istate::PairHqReply* out) override {
        if (const Status s = enter("PairHq"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        pairings.push_back(*in);
        out->set_ok(true);
        return run(on_pair, *in, *out);
    }
    Status Power(Ctx*, const istate::PowerRequest* in, common::Ack* out) override {
        if (const Status s = enter("Power"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        if (!has_power) return Status(grpc::StatusCode::UNIMPLEMENTED, "");
        powers.push_back(*in);
        out->set_ok(true);
        return run(on_power, *in, *out);
    }
    Status Reset(Ctx*, const istate::ResetRequest* in, common::Ack* out) override {
        if (const Status s = enter("Reset"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        resets.push_back(*in);
        out->set_ok(true);
        return run(on_reset, *in, *out);
    }
    Status UnpairHq(Ctx*, const istate::UnpairHqRequest*, common::Ack* out) override {
        if (const Status s = enter("UnpairHq"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        hq = {};
        hq.set_state("unpaired");
        out->set_ok(true);
        return Status::OK;
    }
    Status GetHqLink(Ctx*, const istate::HqLinkRequest*, istate::HqLinkStatus* out) override {
        if (const Status s = enter("GetHqLink"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        *out = hq;
        return Status::OK;
    }
    Status GetUpdateStatus(Ctx*, const istate::UpdateStatusRequest*,
                           istate::UpdateStatus* out) override {
        if (const Status s = enter("GetUpdateStatus"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        *out = updates;
        return Status::OK;
    }
    Status UpdateAction(Ctx*, const istate::UpdateActionRequest* in, common::Ack* out) override {
        if (const Status s = enter("UpdateAction"); !s.ok()) return s;
        const std::lock_guard lock(mu);
        update_actions.push_back(*in);
        out->set_ok(true);
        return run(on_update_action, *in, *out);
    }
    Status UploadUpdate(Ctx*, grpc::ServerReader<istate::UploadUpdateChunk>* reader,
                        istate::UploadUpdateReply* out) override {
        if (const Status s = enter("UploadUpdate"); !s.ok()) return s;
        istate::UploadUpdateChunk chunk;
        if (!reader->Read(&chunk)) return {grpc::StatusCode::INVALID_ARGUMENT, "no header"};
        const std::lock_guard lock(mu);
        upload_header = chunk;
        upload_data.clear();
        upload_largest_chunk = 0;
        std::size_t received = 0;
        while (reader->Read(&chunk)) {
            received += chunk.data().size();
            if (keep_upload) upload_data += chunk.data();
            upload_largest_chunk = std::max(upload_largest_chunk, chunk.data().size());
            if (!on_upload_chunk) continue;
            if (const Status s = on_upload_chunk(received); !s.ok()) return s;
        }
        *out = upload_reply;
        return Status::OK;
    }

    TempDir dir_;
    std::unique_ptr<grpc::Server> server_;
};

}  // namespace test
