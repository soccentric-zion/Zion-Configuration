// Run external programs with an argument vector. No shell is ever involved.
#pragma once
#include <optional>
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

}  // namespace wc
