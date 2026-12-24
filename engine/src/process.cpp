#include "wc/process.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <mutex>

extern char** environ;

namespace wc {

namespace {

class Fd {
public:
    Fd() = default;
    Fd(const Fd&) = delete;
    Fd& operator=(const Fd&) = delete;
    ~Fd() { reset(); }
    int get() const { return fd_; }
    void set(int fd) {
        reset();
        fd_ = fd;
    }
    void reset() {
        if (fd_ >= 0) ::close(fd_);
        fd_ = -1;
    }

private:
    int fd_ = -1;
};

bool make_pipe(Fd& r, Fd& w) {
    int p[2];
    if (::pipe2(p, O_CLOEXEC) != 0) return false;
    r.set(p[0]);
    w.set(p[1]);
    return true;
}

class Actions {
public:
    Actions() { posix_spawn_file_actions_init(&a_); }
    ~Actions() { posix_spawn_file_actions_destroy(&a_); }
    Actions(const Actions&) = delete;
    Actions& operator=(const Actions&) = delete;
    posix_spawn_file_actions_t* get() { return &a_; }

private:
    posix_spawn_file_actions_t a_{};
};

}  // namespace

ProcessResult run_process(const std::string& cmd, const std::vector<std::string>& args,
                          const std::optional<std::string>& input) {
    // A child that closes stdin early must not kill the daemon.
    static std::once_flag sigpipe;
    std::call_once(sigpipe, [] { ::signal(SIGPIPE, SIG_IGN); });

    ProcessResult res;
    Fd in_r, in_w, out_r, out_w, err_r, err_w;
    if (!make_pipe(in_r, in_w) || !make_pipe(out_r, out_w) || !make_pipe(err_r, err_w)) {
        res.err = std::strerror(errno);
        return res;
    }

    Actions actions;
    posix_spawn_file_actions_adddup2(actions.get(), in_r.get(), 0);
    posix_spawn_file_actions_adddup2(actions.get(), out_w.get(), 1);
    posix_spawn_file_actions_adddup2(actions.get(), err_w.get(), 2);

    std::vector<char*> argv;
    argv.push_back(const_cast<char*>(cmd.c_str()));
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);

    pid_t pid = 0;
    const int rc = posix_spawnp(&pid, cmd.c_str(), actions.get(), nullptr, argv.data(), environ);
    in_r.reset();
    out_w.reset();
    err_w.reset();
    if (rc != 0) {
        res.err = std::strerror(rc);
        return res;
    }
    res.started = true;

    std::size_t written = 0;
    if (!input || input->empty())
        in_w.reset();
    else
        ::fcntl(in_w.get(), F_SETFL, O_NONBLOCK);

    while (in_w.get() >= 0 || out_r.get() >= 0 || err_r.get() >= 0) {
        pollfd fds[3] = {
            {in_w.get(), POLLOUT, 0}, {out_r.get(), POLLIN, 0}, {err_r.get(), POLLIN, 0}};
        if (::poll(fds, 3, -1) < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[0].revents) {
            const ssize_t n = ::write(in_w.get(), input->data() + written, input->size() - written);
            if (n > 0) written += static_cast<std::size_t>(n);
            if ((n < 0 && errno != EAGAIN && errno != EINTR) || written == input->size())
                in_w.reset();
        }
        auto drain = [](Fd& fd, short revents, std::string& into) {
            if (!revents) return;
            char buf[8192];
            const ssize_t n = ::read(fd.get(), buf, sizeof buf);
            if (n > 0)
                into.append(buf, static_cast<std::size_t>(n));
            else if (n == 0 || errno != EINTR)
                fd.reset();
        };
        drain(out_r, fds[1].revents, res.out);
        drain(err_r, fds[2].revents, res.err);
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return res;
    }
    if (WIFEXITED(status)) res.code = WEXITSTATUS(status);
    return res;
}

std::string run_cmd(const std::string& cmd, const std::vector<std::string>& args,
                    const std::optional<std::string>& input) {
    const auto r = run_process(cmd, args, input);
    if (!r.ok())
        throw CommandError(
            "command `" + cmd + "` failed (" +
            (r.code ? "exit " + std::to_string(*r.code) : std::string("no exit code")) +
            "): " + r.err);
    return r.out;
}

std::string curl_quote(const std::string& value) {
    std::string out = "\"";
    for (const char c : value) {
        if (c == '\n')
            out += "\\n";
        else if (c == '\r')
            out += "\\r";
        else {
            if (c == '"' || c == '\\') out += '\\';
            out += c;
        }
    }
    return out + "\"";
}

std::string run_curl(const std::string& url, const std::string& options) {
    // -q: no ~/.curlrc. Only the web protocols, whatever the URL says.
    return run_cmd("curl",
                   {"-q", "--fail", "--silent", "--show-error", "--globoff", "--max-time", "10",
                    "--proto", "=http,https", "--config", "-"},
                   options + "url = " + curl_quote(url) + "\n");
}

}  // namespace wc
