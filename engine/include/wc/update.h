// Firmware update backends (RAUC on a device, a mock for tests).
#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "wc/json_util.h"

namespace wc {

// Set at configure time (WEBCONFIG_PLATFORM / WEBCONFIG_VARIANT).
const char* build_platform();
std::optional<std::string> build_variant();

class UpdateError : public std::runtime_error {
public:
    enum class Kind { Io, Signature, Incompatible, IncompatibleVariant, Dbus, Other };
    UpdateError(Kind kind, const std::string& what) : std::runtime_error(what), kind_(kind) {}
    Kind kind() const { return kind_; }

private:
    Kind kind_;
};

struct SlotStatus {
    std::string slot;
    std::string version;
    bool running = false;
    bool confirmed = false;
    std::string state;
};

struct BundleManifest {
    std::string platform;
    std::optional<std::string> variant;
    std::string version;
    std::optional<std::string> description;
};

enum class InstallStage { Verify, Write, Done, Failed };

struct InstallProgress {
    InstallStage stage = InstallStage::Verify;
    std::uint8_t percent = 0;
    std::string message;
};

void to_json(Json& j, const SlotStatus& v);
void from_json(const Json& j, SlotStatus& v);
void to_json(Json& j, const BundleManifest& v);
void from_json(const Json& j, BundleManifest& v);
void to_json(Json& j, InstallStage v);
void to_json(Json& j, const InstallProgress& v);

using ProgressFn = std::function<void(const InstallProgress&)>;

class UpdateBackend {
public:
    virtual ~UpdateBackend() = default;
    virtual std::vector<SlotStatus> slots() = 0;
    virtual BundleManifest verify_bundle(const std::string& bundle_path) = 0;
    virtual void install(const std::string& bundle_path, const ProgressFn& on_progress) = 0;
    virtual void reboot_to_apply() = 0;
    virtual void mark_good() = 0;
};

// Throw UpdateError if the bundle was built for another platform or variant.
void check_compatibility(const BundleManifest& manifest);
void check_compatibility_against(const BundleManifest& manifest, const std::string& platform,
                                 const std::optional<std::string>& variant);
BundleManifest parse_manifest_from_rauc_info(const std::string& info);

// Reads `<bundle>.manifest.json` and records what was asked of it.
class MockUpdateBackend : public UpdateBackend {
public:
    explicit MockUpdateBackend(std::vector<SlotStatus> slots = {}) : slots_(std::move(slots)) {}

    std::vector<SlotStatus> slots() override { return slots_; }
    BundleManifest verify_bundle(const std::string& bundle_path) override;
    void install(const std::string& bundle_path, const ProgressFn& on_progress) override;
    void reboot_to_apply() override;
    void mark_good() override;

    std::vector<std::string> installs() const;
    bool rebooted() const;
    bool marked_good() const;

private:
    std::vector<SlotStatus> slots_;
    mutable std::mutex mutex_;
    std::vector<std::string> installs_;
    bool rebooted_ = false;
    bool marked_good_ = false;
};

class RaucUpdateBackend : public UpdateBackend {
public:
    std::vector<SlotStatus> slots() override;
    BundleManifest verify_bundle(const std::string& bundle_path) override;
    void install(const std::string& bundle_path, const ProgressFn& on_progress) override;
    void reboot_to_apply() override;
    void mark_good() override;
};

}  // namespace wc
