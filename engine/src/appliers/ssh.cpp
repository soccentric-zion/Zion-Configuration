#include "util.h"
#include "wc/appliers.h"

namespace wc {

using namespace detail;

namespace {
const char* kSshd = "sshd.service";
const char* kGetty = "serial-getty@ttyS0.service";

void check_keys(const std::string& keys) {
    if (keys.find("-----BEGIN") != std::string::npos)
        throw invalid("authorized_keys must not contain private key material");
    static const char* types[] = {"ssh-rsa",
                                  "ssh-ed25519",
                                  "ssh-dss",
                                  "ecdsa-sha2-nistp256",
                                  "ecdsa-sha2-nistp384",
                                  "ecdsa-sha2-nistp521",
                                  "sk-ssh-ed25519@openssh.com",
                                  "sk-ecdsa-sha2-nistp256@openssh.com"};
    for (const auto& raw : lines(keys)) {
        const auto line = trim(raw);
        if (line.empty() || line.front() == '#') continue;
        bool known = false;
        for (const char* t : types) known = known || starts_with(line, t);
        if (!known)
            throw invalid("authorized_keys line is not a recognized OpenSSH public key: " + line);
        const auto parts = split_ws(line);
        if (parts.size() < 2)
            throw invalid("authorized_keys line is missing its base64 key blob: " + line);
        if (!only(parts[1], "+/="))
            throw invalid("authorized_keys key blob is not valid base64: " + line);
    }
}
}  // namespace

void SshApplier::validate(const Sysroot&, const Config& config) const {
    check_keys(config.system.ssh.authorized_keys);
}

ApplyOutcome SshApplier::apply(const Sysroot& root, const Config& config) const {
    const auto& ssh = config.system.ssh;
    check_keys(ssh.authorized_keys);
    const auto path = root.join("/root/.ssh/authorized_keys");
    io([&] {
        make_dirs(path.parent_path());
        return 0;
    });
    chmod_quietly(path.parent_path(), 0700);
    const auto backup = FileBackup::capture(path);
    auto normalized = ssh.authorized_keys;
    normalized.erase(normalized.find_last_not_of(" \t\r\n\v\f") + 1);
    if (normalized.empty()) {
        remove_if_exists(path);
    } else {
        write_with_parents(path, normalized + "\n");
        chmod_quietly(path, 0600);
    }
    {
        const std::lock_guard<std::mutex> lock(mu_);
        keys_ = backup;
    }
    if (root.is_real_root()) {
        if (ssh.sshd_enabled) {
            run_cmd("systemctl", {"enable", kSshd});
            run_cmd("systemctl", {"start", kSshd});
        } else {
            try_cmd("systemctl", {"stop", kSshd});
            run_cmd("systemctl", {"disable", kSshd});
        }
        if (ssh.serial_getty_enabled) {
            try_cmd("systemctl", {"enable", kGetty});
            try_cmd("systemctl", {"start", kGetty});
        } else {
            try_cmd("systemctl", {"stop", kGetty});
            try_cmd("systemctl", {"disable", kGetty});
        }
    }
    return ApplyOutcome::committed();
}

// Restores authorized_keys only; unit state is not rolled back (see PORTING.md).
void SshApplier::rollback(const Sysroot&) const {
    const std::lock_guard<std::mutex> lock(mu_);
    if (!keys_) return;
    const auto b = std::move(*keys_);
    keys_.reset();
    b.restore();
}

}  // namespace wc
