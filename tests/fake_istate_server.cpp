// A stand-in for istate as its own process, for tests that need the real daemon
// or a browser. Prints its socket path. Pairing tokens named after an error code
// fail with it; an update moves through its phases with time. While the file
// $FAKE_ISTATE_SLOW exists, the update status takes 3 s.
#include <iostream>

#include "fake_istate.h"

int main() {
    test::FakeIstate hub;
    using Status = grpc::Status;
    const auto set_slots = [&hub](bool on_b, const char* health, const char* next_version) {
        hub.updates.clear_slots();
        for (const bool b : {false, true}) {
            auto* s = hub.updates.add_slots();
            s->set_name(b ? "B" : "A");
            s->set_os_version(b ? next_version : "2.0.0");
            s->set_running(b == on_b);
            s->set_health(b == on_b ? health : b ? "unknown" : "confirmed");
        }
    };
    hub.updates.set_available(true);
    hub.updates.set_phase("idle");
    set_slots(false, "confirmed", "");
    hub.configs["networkd"] = "{interfaces: [], dns: {servers: []}}";
    hub.hq.set_state("unpaired");
    hub.on_pair = [&hub](const instr::istate::PairHqRequest& in, instr::istate::PairHqReply& out) {
        if (in.pairing_token() != "good") {
            out.set_ok(false);
            out.set_error_code(in.pairing_token());
            out.set_error("detail from the device");
            return Status::OK;
        }
        out.set_device_id("dev-1");
        hub.hq.set_state("online");
        hub.hq.set_endpoint(in.endpoint());
        hub.hq.set_device_id("dev-1");
        return Status::OK;
    };
    hub.upload_reply.set_ok(true);
    hub.upload_reply.set_package_id("p1");
    hub.upload_reply.set_version("2.1.0");
    hub.upload_reply.set_signature_valid(true);
    hub.upload_reply.set_compatible(true);
    hub.keep_upload = false;
    hub.on_upload_chunk = [&](std::size_t n) {
        if (n == hub.upload_header.size_bytes()) {
            hub.updates.set_package_id("p1");
            hub.updates.set_detail("version 2.1.0 is ready to install");
        }
        return Status::OK;
    };
    const char* slow = std::getenv("FAKE_ISTATE_SLOW");
    hub.before = [&](const std::string& method) {
        if (slow && method == "GetUpdateStatus" && wc::fs::exists(slow))
            std::this_thread::sleep_for(std::chrono::seconds(3));
        const std::lock_guard lock(hub.mu);
        if (method != "GetUpdateStatus" || hub.updates.phase() != "writing-rootfs")
            return Status::OK;
        hub.updates.set_percent(std::min(100u, hub.updates.percent() + 25));
        if (hub.updates.percent() == 100) {
            hub.updates.set_phase("awaiting-reboot");
            set_slots(false, "confirmed", "2.1.0");
            hub.updates.mutable_slots(1)->set_health("pending-boot");
        }
        return Status::OK;
    };
    hub.on_update_action = [&](const instr::istate::UpdateActionRequest& in, instr::common::Ack&) {
        const auto& a = in.action();
        if (a == "install") {
            hub.updates.set_phase("writing-rootfs");
            hub.updates.set_percent(0);
        } else if (a == "cancel") {
            hub.updates.set_phase("cancelled");
        } else {
            hub.updates.set_phase("idle");
            hub.updates.clear_package_id();
            hub.updates.clear_detail();
            if (a == "reboot") set_slots(true, "trial", "2.1.0");
            if (a == "confirm") set_slots(true, "confirmed", "2.1.0");
            if (a == "rollback") set_slots(false, "confirmed", "2.1.0");
        }
        std::cout << a << std::endl;
        return Status::OK;
    };
    std::cout << hub.socket() << std::endl;
    std::this_thread::sleep_for(std::chrono::hours(1));
}
