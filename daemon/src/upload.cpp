#include "upload.h"

#include <algorithm>

#include "http.h"
#include "wc/crypto.h"
#include "wc/log.h"

namespace wcd {

UpdateUpload::~UpdateUpload() {
    {
        const std::lock_guard lock(mu_);
        cancelled_ = true;
    }
    changed_.notify_all();
    if (worker_.joinable()) worker_.join();
}

std::string UpdateUpload::start(const std::string& filename, std::uint64_t size,
                                const std::string& actor) {
    std::unique_lock lock(mu_);
    if (running_)
        throw ApiError::conflict("another upload is in progress; try again when it has ended");
    if (worker_.joinable()) worker_.join();  // finished; it needs no lock any more
    id_ = wc::hex_encode(wc::random_bytes(16));
    piece_.clear();
    taken_ = last_ = 0;
    cancelled_ = false;
    running_ = true;
    progress_ = {};
    progress_.size = size;
    instr::istate::UploadUpdateChunk header;
    header.set_filename(filename);
    header.set_size_bytes(size);
    header.set_actor(actor);
    worker_ = std::thread([this, header] { run(header); });
    return id_;
}

void UpdateUpload::require(const std::string& id) const {
    if (id.empty() || id != id_) throw ApiError(404, "this upload does not exist any more");
}

std::uint64_t UpdateUpload::put(const std::string& id, std::uint64_t offset,
                                std::string_view piece) {
    std::unique_lock lock(mu_);
    require(id);
    const auto failed = [&] { return progress_.state == State::Failed; };
    if (failed()) throw ApiError::engine(progress_.error);
    // The reply to the last piece was lost and the browser repeats it.
    if (last_ > 0 && piece.size() == last_ && offset + last_ == progress_.received)
        return progress_.received;
    if (progress_.state != State::Receiving || offset != progress_.received)
        throw ApiError::conflict("unexpected piece at " + std::to_string(offset) + "; have " +
                                 std::to_string(progress_.received));
    if (piece.empty() || piece.size() > progress_.size - progress_.received)
        throw ApiError::bad_request("the piece does not fit the announced size");
    // The wait is the back-pressure: the browser sends no more until it ends.
    if (!changed_.wait_for(lock, idle_, [&] {
            return id != id_ || !running_ || cancelled_ || taken_ == piece_.size();
        })) {
        cancelled_ = true;
        progress_.state = State::Failed;
        progress_.error = "the update service stopped taking data";
        changed_.notify_all();
    }
    require(id);
    if (failed()) throw ApiError::engine(progress_.error);
    if (progress_.state == State::Receiving) {
        piece_.assign(piece);
        taken_ = 0;
        last_ = piece.size();
        progress_.received += last_;
        if (progress_.received == progress_.size) progress_.state = State::Checking;
    }
    changed_.notify_all();
    return progress_.received;
}

UpdateUpload::Progress UpdateUpload::progress(const std::string& id) {
    const std::lock_guard lock(mu_);
    require(id);
    return progress_;
}

void UpdateUpload::cancel(const std::string& id) {
    const std::lock_guard lock(mu_);
    require(id);
    if (!running_) return;
    cancelled_ = true;
    progress_.state = State::Failed;
    progress_.error = "the upload was cancelled";
    changed_.notify_all();
}

std::size_t UpdateUpload::read(char* buffer, std::size_t max) {
    std::unique_lock lock(mu_);
    const auto ready = [&] {
        return cancelled_ || taken_ < piece_.size() || progress_.received == progress_.size;
    };
    if (!changed_.wait_for(lock, idle_, ready))
        throw std::runtime_error("the browser stopped sending the file");
    if (cancelled_) throw std::runtime_error("the upload was cancelled");
    const std::size_t n = std::min(max, piece_.size() - taken_);
    std::copy_n(piece_.data() + taken_, n, buffer);
    taken_ += n;
    if (taken_ == piece_.size()) changed_.notify_all();
    return n;
}

void UpdateUpload::run(instr::istate::UploadUpdateChunk header) {
    instr::istate::UploadUpdateReply reply;
    std::string error;
    try {
        reply = client_.upload_update(
            header, [this](char* buffer, std::size_t max) { return read(buffer, max); });
        if (!reply.ok())
            error = reply.error().empty() ? "the update service refused the file" : reply.error();
    } catch (const std::exception& e) {
        error = e.what();
    }
    if (!error.empty()) spdlog::warn("update upload failed: {}", error);
    const std::lock_guard lock(mu_);
    if (progress_.state != State::Failed) {  // else cancelled, with its reason
        progress_.state = error.empty() ? State::Done : State::Failed;
        progress_.error = error;
        progress_.reply = reply;
    }
    std::string().swap(piece_);
    taken_ = 0;
    running_ = false;
    changed_.notify_all();
}

}  // namespace wcd
