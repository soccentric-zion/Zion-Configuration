// Client of the on-device hub (istate): gRPC over a Unix socket. istate owns
// all device state; everything the UI reads or changes goes through here.
#pragma once
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>

#include "istate.grpc.pb.h"

namespace wc {

namespace istate = instr::istate;

inline constexpr const char* kIstateSocket = "/run/instrumentation/configuration.sock";

class IstateError : public std::runtime_error {
public:
    enum class Kind {
        Starting,     // not reached yet since this client was made; see set_startup()
        Unavailable,  // not running, not reachable, or it went away mid-call
        Timeout,
        NotFound,
        Invalid,  // istate refused the arguments
        Denied,
        Unsupported,  // this istate does not implement the call
        Internal,
    };
    IstateError(Kind kind, const std::string& what) : std::runtime_error(what), kind_(kind) {}
    Kind kind() const { return kind_; }

private:
    Kind kind_;
};

// Thread-safe. The connection is made on first use and again after istate
// restarts. Every method throws IstateError; none retries a call that may
// already have been carried out.
class IstateClient {
public:
    explicit IstateClient(std::string socket_path = kIstateSocket);
    ~IstateClient();
    IstateClient(const IstateClient&) = delete;
    IstateClient& operator=(const IstateClient&) = delete;

    // Overrides every per-call deadline; for tests.
    void set_deadline(std::chrono::milliseconds d) { deadline_override_ = d; }

    // For this long after now, an istate that was never reached is starting, not
    // broken: calls fail with Kind::Starting.
    void set_startup(std::chrono::milliseconds window);
    // While istate is starting, waits for it, at most `max`.
    void wait_ready(std::chrono::milliseconds max);

    istate::SystemInfo system_info();
    istate::ConfigSnapshot get_config(const std::string& daemon);
    // Values are recorded as local edits. A reply with ok=false or with
    // rejected_paths is returned, not thrown.
    istate::SetConfigReply set_config(const std::string& daemon, const std::string& yaml,
                                      const std::string& actor, bool force = false);
    instr::common::Ack confirm_change(const std::string& change_id, const std::string& actor);
    // Undoes a waiting change now instead of at its deadline.
    instr::common::Ack revert_change(const std::string& change_id, const std::string& actor);
    istate::SpokeStatusList list_spokes();
    instr::common::Ack spoke_control(const std::string& daemon, const std::string& action,
                                     const std::string& reason);
    // Runs one operation of a spoke's command table.
    instr::common::Ack relay(const std::string& daemon, const std::string& op,
                             const std::string& json_args = "{}");

    // Erases the device's settings and state and restores the defaults. The
    // factory data and the HQ link's backup stay.
    instr::common::Ack reset(const std::string& actor);
    // Restarts the device, which then erases everything but its identity:
    // settings, HQ pairing, logs, backups and the accounts of this UI.
    instr::common::Ack factory_reset(const std::string& actor);
    // `action` is reboot or poweroff. Code "busy": an update is being installed.
    instr::common::Ack power(const std::string& action, const std::string& actor);

    istate::PairHqReply pair_hq(const istate::PairHqRequest& req);
    instr::common::Ack unpair_hq(const std::string& actor);
    istate::HqLinkStatus hq_link();

    istate::UpdateStatus update_status();
    instr::common::Ack update_action(const std::string& action, const std::string& package_id,
                                     const std::string& actor);
    // Streams an update package. `header` carries filename, size_bytes, sha256
    // and actor. `read` fills the buffer with up to `max` bytes and returns the
    // count, 0 at the end; an exception from it cancels the upload.
    using ReadChunk = std::function<std::size_t(char* buffer, std::size_t max)>;
    istate::UploadUpdateReply upload_update(const istate::UploadUpdateChunk& header,
                                            const ReadChunk& read);

    // Calls `line` for each log line until it returns false, `max_time` has
    // passed, or istate ends the stream. Keep-alive messages are skipped;
    // `idle` runs for them and may also return false to stop.
    void stream_logs(const istate::TailSpec& spec, std::chrono::milliseconds max_time,
                     const std::function<bool(const instr::logmanager::TailLine&)>& line,
                     const std::function<bool()>& idle = {});

private:
    void connect();
    bool starting() const;
    void start(grpc::ClientContext& ctx, std::chrono::milliseconds deadline);
    template <class Req, class Reply>
    Reply unary(grpc::Status (istate::ConfigurationApi::Stub::*method)(grpc::ClientContext*,
                                                                       const Req&, Reply*),
                const Req& req, std::chrono::milliseconds deadline);

    std::string path_;
    std::chrono::milliseconds deadline_override_{0};
    std::chrono::steady_clock::time_point startup_ends_{};
    std::atomic<bool> reached_{false};
    std::shared_ptr<grpc::Channel> channel_;
    std::unique_ptr<istate::ConfigurationApi::Stub> stub_;
};

}  // namespace wc
