// Proof of physical possession for creating the first administrator: a code
// that the image shows only on the serial console.
#pragma once
#include <chrono>
#include <mutex>
#include <string>

#include "wc/fs.h"

namespace wcd {

class SetupCode {
public:
    static constexpr int kTriesPerRound = 5;

    // `file` holds the code; failed tries are counted in the database `db`.
    SetupCode(wc::fs::path file, wc::fs::path db,
              std::chrono::seconds pause = std::chrono::seconds(60));

    // Whether a usable code is on disk.
    bool available() const;
    // Whether the file is there but empty, cut short or not a code.
    bool damaged() const;
    // Throws ApiError unless `given` is the code. Every fifth failure starts a
    // pause. The count is stored before the comparison, and a round that was
    // used up starts its pause again after a restart, so restarting the daemon
    // never gives extra tries.
    void check(const std::string& given);
    // Removes the code and the count once an administrator exists.
    void retire();
    // Replaces the code with a new one, atomically: a power cut leaves the old
    // file or the new one. The image shows the new code on the console.
    void renew();

    // Writes a code if the file is missing and never replaces one: the image's
    // own service may be creating it at the same moment. The caller has made
    // sure that no administrator exists. Whether this call created the code.
    bool create_missing();

    // Whether a missing file is made here, set when its place is configured.
    bool creates_missing = false;

    const wc::fs::path& file() const { return file_; }

    // Held for the whole claim, so exactly one of several claims wins.
    std::mutex claim;

private:
    wc::fs::path file_;
    wc::fs::path db_;
    std::chrono::seconds pause_;
    std::chrono::steady_clock::time_point paused_at_;
};

}  // namespace wcd
