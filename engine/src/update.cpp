#include "wc/update.h"

#include <sstream>

#include "wc/applier.h"
#include "wc/fs.h"

#ifndef WEBCONFIG_PLATFORM
#define WEBCONFIG_PLATFORM "zion"
#endif

namespace wc {
namespace {

std::string run_as(UpdateError::Kind kind, const char* prefix, const std::string& cmd,
                   const std::vector<std::string>& args) {
    try {
        return run_cmd(cmd, args);
    } catch (const ApplyError& e) {
        throw UpdateError(kind, std::string(prefix) + e.what());
    }
}

UpdateError other(const std::string& m) {
    return {UpdateError::Kind::Other, "operation failed: " + m};
}

std::string unquote(const std::string& raw) {
    std::string s = trim(raw);
    if (s.size() >= 2 && s.front() == '\'' && s.back() == '\'') s = s.substr(1, s.size() - 2);
    return s;
}

constexpr const char* kSignature = "signature verification failed: ";

}  // namespace

const char* build_platform() { return WEBCONFIG_PLATFORM; }

std::optional<std::string> build_variant() {
#ifdef WEBCONFIG_VARIANT
    return std::string(WEBCONFIG_VARIANT);
#else
    return std::nullopt;
#endif
}

void check_compatibility_against(const BundleManifest& manifest, const std::string& platform,
                                 const std::optional<std::string>& variant) {
    if (manifest.platform != platform)
        throw UpdateError(UpdateError::Kind::Incompatible,
                          "bundle incompatible: bundle platform \"" + manifest.platform +
                              "\" != device \"" + platform + "\"");
    if (manifest.variant && variant && *manifest.variant != *variant)
        throw UpdateError(UpdateError::Kind::IncompatibleVariant,
                          "bundle incompatible: bundle variant \"" + *manifest.variant +
                              "\" != device \"" + *variant + "\"");
}

void check_compatibility(const BundleManifest& manifest) {
    check_compatibility_against(manifest, build_platform(), build_variant());
}

BundleManifest parse_manifest_from_rauc_info(const std::string& info) {
    BundleManifest m;
    std::istringstream in(info);
    for (std::string raw; std::getline(in, raw);) {
        const std::string line = trim(raw);
        const auto after = [&line](const char* prefix) -> std::optional<std::string> {
            const std::string p = prefix;
            if (line.rfind(p, 0) != 0) return std::nullopt;
            return unquote(line.substr(p.size()));
        };
        if (const auto v = after("Compatible:")) {
            m.platform = *v;
        } else if (const auto ver = after("Version:")) {
            m.version = *ver;
        } else if (const auto var = after("Variant:")) {
            if (!var->empty()) m.variant = *var;
        } else if (const auto desc = after("Description:")) {
            m.description = *desc;
        }
    }
    return m;
}

BundleManifest MockUpdateBackend::verify_bundle(const std::string& bundle_path) {
    BundleManifest manifest;
    try {
        manifest = parse_as<BundleManifest>(parse_json(read_file(bundle_path + ".manifest.json")));
    } catch (const std::system_error& e) {
        throw other(std::string("read manifest: ") + e.what());
    } catch (const JsonError& e) {
        throw other(e.what());
    }
    check_compatibility(manifest);
    return manifest;
}

void MockUpdateBackend::install(const std::string& bundle_path, const ProgressFn& on_progress) {
    on_progress({InstallStage::Write, 50, "writing inactive slot"});
    on_progress({InstallStage::Done, 100, "done"});
    std::lock_guard lock(mutex_);
    installs_.push_back(bundle_path);
}

void MockUpdateBackend::reboot_to_apply() {
    std::lock_guard lock(mutex_);
    rebooted_ = true;
}

void MockUpdateBackend::mark_good() {
    std::lock_guard lock(mutex_);
    marked_good_ = true;
}

std::vector<std::string> MockUpdateBackend::installs() const {
    std::lock_guard lock(mutex_);
    return installs_;
}
bool MockUpdateBackend::rebooted() const {
    std::lock_guard lock(mutex_);
    return rebooted_;
}
bool MockUpdateBackend::marked_good() const {
    std::lock_guard lock(mutex_);
    return marked_good_;
}

std::vector<SlotStatus> RaucUpdateBackend::slots() {
    const auto out =
        run_as(UpdateError::Kind::Dbus, "dbus error: ", "rauc", {"status", "--output-format=json"});
    try {
        return parse_as<std::vector<SlotStatus>>(parse_json(out));
    } catch (const JsonError& e) {
        throw other(e.what());
    }
}

BundleManifest RaucUpdateBackend::verify_bundle(const std::string& bundle_path) {
    const auto info =
        run_as(UpdateError::Kind::Signature, kSignature, "rauc", {"info", bundle_path});
    auto manifest = parse_manifest_from_rauc_info(info);
    check_compatibility(manifest);
    return manifest;
}

void RaucUpdateBackend::install(const std::string& bundle_path, const ProgressFn& on_progress) {
    on_progress({InstallStage::Verify, 5, "verifying signature"});
    on_progress({InstallStage::Write, 50, "writing inactive slot"});
    run_as(UpdateError::Kind::Other, "operation failed: ", "rauc", {"install", bundle_path});
    on_progress({InstallStage::Done, 100, "done"});
}

void RaucUpdateBackend::reboot_to_apply() {
    run_as(UpdateError::Kind::Other, "operation failed: ", "systemctl", {"reboot"});
}

void RaucUpdateBackend::mark_good() {
    run_as(UpdateError::Kind::Other, "operation failed: ", "rauc", {"status", "mark-good"});
}

void to_json(Json& j, const SlotStatus& v) {
    j = Json{{"slot", v.slot},
             {"version", v.version},
             {"running", v.running},
             {"confirmed", v.confirmed},
             {"state", v.state}};
}
void from_json(const Json& j, SlotStatus& v) {
    expect_object(j);
    required(j, "slot", v.slot);
    required(j, "version", v.version);
    required(j, "running", v.running);
    required(j, "confirmed", v.confirmed);
    required(j, "state", v.state);
}
void to_json(Json& j, const BundleManifest& v) {
    j = Json{{"platform", v.platform},
             {"variant", encode(v.variant)},
             {"version", v.version},
             {"description", encode(v.description)}};
}
void from_json(const Json& j, BundleManifest& v) {
    expect_object(j);
    required(j, "platform", v.platform);
    field(j, "variant", v.variant);
    required(j, "version", v.version);
    field(j, "description", v.description);
}
void to_json(Json& j, InstallStage v) {
    switch (v) {
        case InstallStage::Verify:
            j = "verify";
            break;
        case InstallStage::Write:
            j = "write";
            break;
        case InstallStage::Done:
            j = "done";
            break;
        case InstallStage::Failed:
            j = "failed";
            break;
    }
}
void to_json(Json& j, const InstallProgress& v) {
    j = Json{{"stage", Json(v.stage)}, {"percent", v.percent}, {"message", v.message}};
}

}  // namespace wc
