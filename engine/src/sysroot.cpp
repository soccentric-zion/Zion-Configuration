#include "wc/sysroot.h"

#include <cstdlib>
#include <stdexcept>

namespace wc {

fs::path Sysroot::join(const std::string& guest) const {
    if (guest.empty() || guest.front() != '/')
        throw std::logic_error("sysroot guest paths must be absolute: " + guest);
    const auto pos = guest.find_first_not_of('/');
    return pos == std::string::npos ? root_ : root_ / guest.substr(pos);
}

fs::path Sysroot::webconfig_dir() const {
    if (const char* d = std::getenv("WEBCONFIG_DATA_DIR"); d && *d) return fs::path(d);
    return join("/data/webconfig");
}

}  // namespace wc
