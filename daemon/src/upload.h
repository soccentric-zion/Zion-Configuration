// One update package on its way from the browser to istate. The browser sends
// it in pieces, each its own request, and each is accepted only when istate has
// taken the one before: at most one piece is ever held here, and none on disk.
#pragma once
#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

#include "wc/istate.h"

namespace wcd {

constexpr std::size_t kUploadPiece = 512 * 1024;

class UpdateUpload {
public:
    enum class State { Receiving, Checking, Done, Failed };
    struct Progress {
        State state = State::Receiving;
        std::uint64_t received = 0;
        std::uint64_t size = 0;
        std::string error;                       // when failed
        instr::istate::UploadUpdateReply reply;  // when done
    };

    // `client` must outlive this object. `idle` without a piece ends the upload.
    explicit UpdateUpload(wc::IstateClient& client,
                          std::chrono::seconds idle = std::chrono::seconds(30))
        : client_(client), idle_(idle) {}
    ~UpdateUpload();
    UpdateUpload(const UpdateUpload&) = delete;
    UpdateUpload& operator=(const UpdateUpload&) = delete;

    // Returns the id of the new upload; ApiError 409 while another one runs.
    std::string start(const std::string& filename, std::uint64_t size, const std::string& actor);
    // Takes the piece at `offset` and returns the bytes received so far. Sending
    // the last piece again is harmless. ApiError when it is refused.
    std::uint64_t put(const std::string& id, std::uint64_t offset, std::string_view piece);
    Progress progress(const std::string& id);
    void cancel(const std::string& id);

private:
    void require(const std::string& id) const;  // with mu_ held
    void run(instr::istate::UploadUpdateChunk header);
    std::size_t read(char* buffer, std::size_t max);

    wc::IstateClient& client_;
    const std::chrono::seconds idle_;
    std::mutex mu_;
    std::condition_variable changed_;
    std::thread worker_;
    bool running_ = false;
    bool cancelled_ = false;
    std::string id_;
    std::string piece_;
    std::size_t taken_ = 0;  // of piece_
    std::size_t last_ = 0;   // size of the last accepted piece
    Progress progress_;
};

}  // namespace wcd
