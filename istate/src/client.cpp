#include "wc/istate.h"

#include <grpcpp/create_channel.h>
#include <unistd.h>

#include <cerrno>
#include <thread>
#include <vector>

namespace wc {
namespace {

using std::chrono::milliseconds;
using std::chrono::seconds;
using Kind = IstateError::Kind;

constexpr milliseconds kConnect{800};  // longer than the longest reconnect back-off
constexpr seconds kRead{5};
constexpr seconds kWrite{20};    // SetConfig and unit control wait for the spoke
constexpr seconds kNetwork{45};  // pairing talks to HQ
constexpr std::chrono::minutes kUpload{30};
constexpr std::size_t kChunk = 256 * 1024;

[[noreturn]] void unavailable(const std::string& why) {
    throw IstateError(Kind::Unavailable, "device service unavailable: " + why);
}

[[noreturn]] void still_starting() {
    throw IstateError(Kind::Starting, "The device is still starting. Try again in a moment.");
}

[[noreturn]] void fail(const grpc::Status& s) {
    const std::string& m = s.error_message();
    switch (s.error_code()) {
        case grpc::StatusCode::UNAVAILABLE:
            unavailable(m);
        case grpc::StatusCode::DEADLINE_EXCEEDED:
            throw IstateError(Kind::Timeout, "device service did not answer in time");
        case grpc::StatusCode::NOT_FOUND:
            throw IstateError(Kind::NotFound, m);
        case grpc::StatusCode::INVALID_ARGUMENT:
        case grpc::StatusCode::FAILED_PRECONDITION:
        case grpc::StatusCode::OUT_OF_RANGE:
            throw IstateError(Kind::Invalid, m);
        case grpc::StatusCode::PERMISSION_DENIED:
        case grpc::StatusCode::UNAUTHENTICATED:
            throw IstateError(Kind::Denied, "device service refused the request: " + m);
        case grpc::StatusCode::UNIMPLEMENTED:
            throw IstateError(Kind::Unsupported,
                              "not available: this version of the device service cannot do it");
        default:
            throw IstateError(Kind::Internal, "device service error: " + m);
    }
}

}  // namespace

IstateClient::IstateClient(std::string socket_path) : path_(std::move(socket_path)) {
    grpc::ChannelArguments args;
    args.SetInt(GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS, 100);
    args.SetInt(GRPC_ARG_MIN_RECONNECT_BACKOFF_MS, 100);
    args.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS, 400);
    // Never consult http_proxy for a local socket, and never share the
    // connection of another client in this process.
    args.SetInt(GRPC_ARG_ENABLE_HTTP_PROXY, 0);
    args.SetInt(GRPC_ARG_USE_LOCAL_SUBCHANNEL_POOL, 1);
    channel_ = grpc::CreateCustomChannel("unix:" + path_, grpc::InsecureChannelCredentials(), args);
    stub_ = istate::ConfigurationApi::NewStub(channel_);
}

IstateClient::~IstateClient() = default;

// Fails quickly, and with the actual reason, when istate cannot be reached.
void IstateClient::connect() {
    if (::access(path_.c_str(), R_OK | W_OK) != 0) {
        if (errno == EACCES) unavailable("no permission to open " + path_);
        if (starting()) still_starting();
        unavailable(path_ + " does not exist");
    }
    if (!channel_->WaitForConnected(std::chrono::system_clock::now() + kConnect)) {
        if (starting()) still_starting();
        unavailable("nothing answers on " + path_);
    }
    reached_ = true;
}

void IstateClient::set_startup(milliseconds window) {
    startup_ends_ = std::chrono::steady_clock::now() + window;
}

bool IstateClient::starting() const {
    return !reached_ && std::chrono::steady_clock::now() < startup_ends_;
}

void IstateClient::wait_ready(milliseconds max) {
    const auto end = std::chrono::steady_clock::now() + max;
    while (starting() && std::chrono::steady_clock::now() < end) {
        if (::access(path_.c_str(), R_OK | W_OK) == 0 &&
            channel_->WaitForConnected(std::chrono::system_clock::now() + milliseconds(200)))
            return;
        std::this_thread::sleep_for(milliseconds(100));
    }
}

void IstateClient::start(grpc::ClientContext& ctx, milliseconds deadline) {
    connect();
    if (deadline_override_.count() > 0) deadline = deadline_override_;
    ctx.set_deadline(std::chrono::system_clock::now() + deadline);
}

template <class Req, class Reply>
Reply IstateClient::unary(grpc::Status (istate::ConfigurationApi::Stub::*method)(
                              grpc::ClientContext*, const Req&, Reply*),
                          const Req& req, milliseconds deadline) {
    grpc::ClientContext ctx;
    start(ctx, deadline);
    Reply reply;
    const grpc::Status s = (stub_.get()->*method)(&ctx, req, &reply);
    if (!s.ok()) fail(s);
    return reply;
}

using Stub = istate::ConfigurationApi::Stub;

istate::SystemInfo IstateClient::system_info() {
    return unary(&Stub::GetSystemInfo, istate::SystemInfoRequest{}, kRead);
}

istate::ConfigSnapshot IstateClient::get_config(const std::string& daemon) {
    istate::GetConfigRequest req;
    req.set_daemon(daemon);
    return unary(&Stub::GetConfig, req, kRead);
}

istate::SetConfigReply IstateClient::set_config(const std::string& daemon, const std::string& yaml,
                                                const std::string& actor, bool force) {
    istate::SetConfigRequest req;
    req.set_daemon(daemon);
    req.set_yaml(yaml);
    req.set_origin(instr::common::ORIGIN_LOCAL);
    req.set_force(force);
    req.set_actor(actor);
    return unary(&Stub::SetConfig, req, kWrite);
}

instr::common::Ack IstateClient::confirm_change(const std::string& change_id,
                                                const std::string& actor) {
    istate::ConfirmChangeRequest req;
    req.set_change_id(change_id);
    req.set_actor(actor);
    return unary(&Stub::ConfirmChange, req, kWrite);
}

instr::common::Ack IstateClient::revert_change(const std::string& change_id,
                                               const std::string& actor) {
    istate::ConfirmChangeRequest req;
    req.set_change_id(change_id);
    req.set_actor(actor);
    return unary(&Stub::RevertChange, req, kWrite);
}

istate::SpokeStatusList IstateClient::list_spokes() {
    return unary(&Stub::ListSpokes, istate::ListSpokesRequest{}, kRead);
}

instr::common::Ack IstateClient::spoke_control(const std::string& daemon, const std::string& action,
                                               const std::string& reason) {
    istate::SpokeControlRequest req;
    req.set_daemon(daemon);
    req.set_action(action);
    req.set_reason(reason);
    return unary(&Stub::SpokeControl, req, kWrite);
}

instr::common::Ack IstateClient::relay(const std::string& daemon, const std::string& op,
                                       const std::string& json_args) {
    istate::RelayRequest req;
    req.set_daemon(daemon);
    req.mutable_command()->set_op(op);
    req.mutable_command()->set_json_args(json_args);
    req.mutable_command()->set_issued_by("configuration");
    return unary(&Stub::RelayCommand, req, kWrite);
}

istate::PairHqReply IstateClient::pair_hq(const istate::PairHqRequest& req) {
    return unary(&Stub::PairHq, req, kNetwork);
}

instr::common::Ack IstateClient::reset(const std::string& actor) {
    istate::ResetRequest req;
    req.set_factory(false);
    req.set_actor(actor);
    return unary(&Stub::Reset, req, kWrite);
}

instr::common::Ack IstateClient::factory_reset(const std::string& actor) {
    istate::ResetRequest req;
    req.set_factory(true);
    req.set_confirmation("FACTORY-RESET");
    req.set_actor(actor);
    return unary(&Stub::Reset, req, kWrite);
}

instr::common::Ack IstateClient::power(const std::string& action, const std::string& actor) {
    istate::PowerRequest req;
    req.set_action(action);
    req.set_actor(actor);
    return unary(&Stub::Power, req, kWrite);
}

instr::common::Ack IstateClient::unpair_hq(const std::string& actor) {
    istate::UnpairHqRequest req;
    req.set_actor(actor);
    return unary(&Stub::UnpairHq, req, kWrite);
}

istate::HqLinkStatus IstateClient::hq_link() {
    return unary(&Stub::GetHqLink, istate::HqLinkRequest{}, kRead);
}

istate::UpdateStatus IstateClient::update_status() {
    return unary(&Stub::GetUpdateStatus, istate::UpdateStatusRequest{}, kRead);
}

instr::common::Ack IstateClient::update_action(const std::string& action,
                                               const std::string& package_id,
                                               const std::string& actor) {
    istate::UpdateActionRequest req;
    req.set_action(action);
    req.set_package_id(package_id);
    req.set_actor(actor);
    return unary(&Stub::UpdateAction, req, kWrite);
}

istate::UploadUpdateReply IstateClient::upload_update(const istate::UploadUpdateChunk& header,
                                                      const ReadChunk& read) {
    grpc::ClientContext ctx;
    start(ctx, kUpload);
    istate::UploadUpdateReply reply;
    const auto writer = stub_->UploadUpdate(&ctx, &reply);
    try {
        istate::UploadUpdateChunk first = header;
        first.clear_data();
        bool open = writer->Write(first);
        istate::UploadUpdateChunk chunk;
        std::vector<char> buffer(kChunk);
        // A failed write means istate has already answered; Finish says why.
        while (open) {
            const std::size_t n = read(buffer.data(), buffer.size());
            if (n == 0) break;
            chunk.set_data(buffer.data(), n);
            open = writer->Write(chunk);
        }
        if (open) writer->WritesDone();
    } catch (...) {
        ctx.TryCancel();
        writer->Finish();
        throw;
    }
    const grpc::Status s = writer->Finish();
    if (!s.ok()) fail(s);
    return reply;
}

void IstateClient::stream_logs(const istate::TailSpec& spec, milliseconds max_time,
                               const std::function<bool(const instr::logmanager::TailLine&)>& line,
                               const std::function<bool()>& idle) {
    grpc::ClientContext ctx;
    start(ctx, max_time);
    const auto reader = stub_->StreamLogs(&ctx, spec);
    instr::logmanager::TailLine in;
    bool stopped = false;
    while (!stopped && reader->Read(&in)) {
        const bool keep_alive = in.source().empty() && in.message().empty();
        stopped = keep_alive ? idle && !idle() : !line(in);
    }
    if (stopped) ctx.TryCancel();
    const grpc::Status s = reader->Finish();
    const bool ended = s.ok() || stopped || s.error_code() == grpc::StatusCode::DEADLINE_EXCEEDED;
    if (!ended) fail(s);
}

}  // namespace wc
