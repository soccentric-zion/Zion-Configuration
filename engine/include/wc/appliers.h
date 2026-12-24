// One applier per system verb. Each writes through the sysroot and runs live
// commands only when the sysroot is the real root.
#pragma once
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "wc/applier.h"
#include "wc/manifest.h"

namespace wc {

#define WC_APPLIER_OVERRIDES(name)                                           \
    const char* id() const override { return name; }                         \
    void validate(const Sysroot& root, const Config& config) const override; \
    ApplyOutcome apply(const Sysroot& root, const Config& config) const override;

class HostnameApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("hostname")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::optional<FileBackup> backup_;
    mutable std::optional<std::string> hostname_;
};

class TimeApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("time")
    void rollback(const Sysroot& root) const override;

private:
    struct Snapshot {
        OptString timezone;
        bool ntp;
        bool ptp;
        OptString ptp_interface;
        bool gps;
    };
    mutable std::mutex mu_;
    mutable std::optional<Snapshot> last_;
    mutable std::optional<FileBackup> dropin_;
};

class SshApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("ssh")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::optional<FileBackup> keys_;
};

class CanApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("can")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
};

class SerialApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("serial")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
};

class GpioApplier : public Applier {
public:
    explicit GpioApplier(std::vector<Peripheral> peripherals)
        : peripherals_(std::move(peripherals)) {}
    WC_APPLIER_OVERRIDES("gpio")
    void rollback(const Sysroot& root) const override;

private:
    std::vector<Peripheral> peripherals_;
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
};

class JournaldApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("journald")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
};

class WireGuardApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("wireguard")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::optional<FileBackup> netdev_;
};

#undef WC_APPLIER_OVERRIDES

std::vector<std::unique_ptr<Applier>> all_appliers(const std::vector<Peripheral>& peripherals);

}  // namespace wc

namespace wc {

std::string render_can_unit(const CanInterface& c);
std::string render_serial_unit(const SerialPort& s);
std::optional<std::string> render_syslog_forwarder(const Config& config);
std::string render_journald(const Config& config);
std::string render_wireguard(const Config& config, const std::string& private_key);

}  // namespace wc
