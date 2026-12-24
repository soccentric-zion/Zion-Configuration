// A rooted view of the target filesystem. Appliers go through this for every
// file so tests can run against a temporary directory.
#pragma once
#include <string>

#include "wc/fs.h"

namespace wc {

class Sysroot {
public:
    Sysroot() : root_("/") {}
    explicit Sysroot(fs::path root) : root_(std::move(root)) {}

    const fs::path& root() const { return root_; }
    // Live system verbs run only against the real root.
    bool is_real_root() const { return root_ == fs::path("/"); }
    // `guest` must be absolute; throws std::logic_error otherwise.
    fs::path join(const std::string& guest) const;
    // Everything the daemon keeps (config.db, certificates): WEBCONFIG_DATA_DIR
    // itself, or /data/webconfig.
    fs::path webconfig_dir() const;
    fs::path share_dir() const { return join("/usr/share/webconfig"); }

private:
    fs::path root_;
};

}  // namespace wc
