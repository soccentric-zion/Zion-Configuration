#include "wc/appliers.h"

namespace wc {

std::vector<std::unique_ptr<Applier>> all_appliers(const std::vector<Peripheral>& peripherals) {
    std::vector<std::unique_ptr<Applier>> v;
    v.push_back(std::make_unique<HostnameApplier>());
    v.push_back(std::make_unique<TimeApplier>());
    v.push_back(std::make_unique<SshApplier>());
    v.push_back(std::make_unique<CanApplier>());
    v.push_back(std::make_unique<SerialApplier>());
    v.push_back(std::make_unique<GpioApplier>(peripherals));
    v.push_back(std::make_unique<JournaldApplier>());
    v.push_back(std::make_unique<WireGuardApplier>());
    return v;
}

}  // namespace wc
