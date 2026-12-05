#include "util.h"
#include "wc/appliers.h"

namespace wc {

using namespace detail;

namespace {
void check_hostname(const std::string& h) {
    if (h.empty() || h.size() > 63)
        throw invalid("hostname length must be 1..=63, got " + std::to_string(h.size()));
    if (h.front() == '-' || h.back() == '-')
        throw invalid("hostname must not start or end with '-'");
    if (!only(h, "-")) throw invalid("hostname must be alphanumeric or '-' only");
}
}  // namespace

void HostnameApplier::validate(const Sysroot&, const Config& config) const {
    if (config.system.hostname) check_hostname(*config.system.hostname);
}

ApplyOutcome HostnameApplier::apply(const Sysroot& root, const Config& config) const {
    if (!config.system.hostname) return ApplyOutcome::committed();
    const auto& hostname = *config.system.hostname;
    check_hostname(hostname);
    const auto path = root.join("/etc/hostname");
    const auto prior = FileBackup::capture(path);
    write_with_parents(path, hostname + "\n");
    if (root.is_real_root()) {
        try {
            run_cmd("hostnamectl", {"set-hostname", hostname});
        } catch (const ApplyError&) {
            try {
                prior.restore();
            } catch (const ApplyError&) {
            }
            throw;
        }
    }
    const std::lock_guard<std::mutex> lock(mu_);
    backup_ = prior;
    hostname_ = hostname;
    return ApplyOutcome::committed();
}

void HostnameApplier::rollback(const Sysroot& root) const {
    const std::lock_guard<std::mutex> lock(mu_);
    if (!backup_) return;
    const auto backup = std::move(*backup_);
    backup_.reset();
    backup.restore();
    const auto previous = std::move(hostname_);
    hostname_.reset();
    if (root.is_real_root() && previous) run_cmd("hostnamectl", {"set-hostname", *previous});
}

}  // namespace wc
