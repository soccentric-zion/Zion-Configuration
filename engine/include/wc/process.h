// Run external programs with an argument vector. No shell is ever involved.
#pragma once
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace wc {

struct ProcessResult {
    bool started = false;
    std::optional<int> code;  // empty if killed by a signal or never started
    std::string out;
    std::string err;
    bool ok() const { return started && code && *code == 0; }
};

// `input`, if given, is written to the child's stdin.
ProcessResult run_process(const std::string& cmd, const std::vector<std::string>& args,
                          const std::optional<std::string>& input = std::nullopt);

// A command that could not run or failed.
struct CommandError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Runs a command and returns its output; throws CommandError if it fails.
std::string run_cmd(const std::string& cmd, const std::vector<std::string>& args,
                    const std::optional<std::string>& input = std::nullopt);

// Runs curl with 10 seconds to finish and returns the body. `options` are lines
// of a curl config file, given on stdin: other users can read a command line,
// and a URL can hold a password or a token.
std::string run_curl(const std::string& url, const std::string& options = "");
// A value for a line of a curl config file.
std::string curl_quote(const std::string& value);

}  // namespace wc
