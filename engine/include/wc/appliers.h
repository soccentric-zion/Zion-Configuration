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
    void validate(const Sysroot& root, const Config& config) const override;  \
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

class NetworkdApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("networkd")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
};

class FirewallApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("firewall")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::optional<FileBackup> backup_;
};

class WifiApplier : public Applier {
public:
    WC_APPLIER_OVERRIDES("wifi")
    void rollback(const Sysroot& root) const override;

private:
    mutable std::mutex mu_;
    mutable std::optional<FileBackup> backup_;
};

class ApApplier : public Applier {
public:
    explicit ApApplier(WifiRadio radio) : radio_(std::move(radio)) {}
    WC_APPLIER_OVERRIDES("ap")
    void rollback(const Sysroot& root) const override;

private:
    WifiRadio radio_;
    mutable std::mutex mu_;
    mutable std::vector<FileBackup> backups_;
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

std::vector<std::unique_ptr<Applier>> all_appliers(const std::vector<Peripheral>& peripherals,
                                                   const WifiRadio& radio);

}  // namespace wc

namespace wc {

struct KnownService {
    const char* id;
    const char* label;
    std::uint16_t port;
    const char* protocol;
};
const std::vector<KnownService>& known_services();
const KnownService* find_service(const std::string& id);

std::string render_nftables(const Config& config);
std::string render_wpa_supplicant(const std::vector<WifiNetwork>& networks);

}  // namespace wc

namespace wc {

std::string render_can_unit(const CanInterface& c);
std::string render_serial_unit(const SerialPort& s);
std::optional<std::string> render_syslog_forwarder(const Config& config);
std::string render_journald(const Config& config);
std::string render_wireguard(const Config& config, const std::string& private_key);

}  // namespace wc
