#include "http/chunked.hpp"

#include <algorithm>
#include <limits>

namespace rdm {

void ChunkedDecoder::Reset() {
    state_ = State::SizeLine;
    line_buf_.clear();
    remaining_chunk_ = 0;
    trailer_bytes_ = 0;
}

Result<ChunkedDecoder::FeedResult> ChunkedDecoder::Feed(
    std::span<const std::byte> data,
    const std::function<void(std::span<const std::byte>)>& on_payload) {
    std::size_t pos = 0;

    while (pos < data.size() && state_ != State::Done) {
        switch (state_) {
        case State::SizeLine: {
            const char ch = static_cast<char>(data[pos++]);
            line_buf_.push_back(ch);
            if (line_buf_.size() > kMaxLineBytes) {
                return MakeError(ErrorCode::ProtocolError, "Chunk size line too long");
            }
            if (line_buf_.size() >= 2 && line_buf_[line_buf_.size() - 2] == '\r' &&
                line_buf_.back() == '\n') {
                std::string_view line(line_buf_.data(), line_buf_.size() - 2);
                const std::size_t semi = line.find(';');
                if (semi != std::string_view::npos) {
                    line = line.substr(0, semi);
                }
                while (!line.empty() && (line.back() == ' ' || line.back() == '\t')) {
                    line.remove_suffix(1);
                }
                if (line.empty()) {
                    return MakeError(ErrorCode::ProtocolError, "Empty chunk size");
                }
                std::uint64_t chunk_sz = 0;
                for (const char hc : line) {
                    std::uint64_t digit = 0;
                    if (hc >= '0' && hc <= '9') {
                        digit = static_cast<std::uint64_t>(hc - '0');
                    } else if (hc >= 'a' && hc <= 'f') {
                        digit = static_cast<std::uint64_t>(10 + (hc - 'a'));
                    } else if (hc >= 'A' && hc <= 'F') {
                        digit = static_cast<std::uint64_t>(10 + (hc - 'A'));
                    } else {
                        return MakeError(ErrorCode::ProtocolError, "Invalid hex digit in chunk size");
                    }
                    if (chunk_sz > (std::numeric_limits<std::uint64_t>::max() - digit) / 16ULL) {
                        return MakeError(ErrorCode::OutOfRange, "Chunk size overflow");
                    }
                    chunk_sz = (chunk_sz << 4U) | digit;
                }
                line_buf_.clear();
                if (chunk_sz == 0) {
                    state_ = State::Trailers;
                } else {
                    remaining_chunk_ = chunk_sz;
                    state_ = State::ChunkData;
                }
            }
            break;
        }
        case State::ChunkData: {
            const std::size_t avail = data.size() - pos;
            const std::size_t take =
                static_cast<std::size_t>(std::min<std::uint64_t>(avail, remaining_chunk_));
            if (take > 0 && on_payload) {
                on_payload(data.subspan(pos, take));
            }
            pos += take;
            remaining_chunk_ -= take;
            if (remaining_chunk_ == 0) {
                state_ = State::ChunkCr;
            }
            break;
        }
        case State::ChunkCr: {
            if (static_cast<char>(data[pos++]) != '\r') {
                return MakeError(ErrorCode::ProtocolError, "Expected CR after chunk payload");
            }
            state_ = State::ChunkLf;
            break;
        }
        case State::ChunkLf: {
            if (static_cast<char>(data[pos++]) != '\n') {
                return MakeError(ErrorCode::ProtocolError, "Expected LF after chunk payload");
            }
            state_ = State::SizeLine;
            break;
        }
        case State::Trailers: {
            const char ch = static_cast<char>(data[pos++]);
            line_buf_.push_back(ch);
            if (++trailer_bytes_ > kMaxTrailerBytes) {
                return MakeError(ErrorCode::ProtocolError, "Chunk trailers exceed limit");
            }
            if (line_buf_.size() >= 2 && line_buf_[line_buf_.size() - 2] == '\r' &&
                line_buf_.back() == '\n') {
                if (line_buf_.size() == 2) {
                    line_buf_.clear();
                    state_ = State::Done;
                } else {
                    line_buf_.clear();
                }
            }
            break;
        }
        case State::Done:
            break;
        }
    }

    return FeedResult{.consumed = pos, .finished = (state_ == State::Done)};
}

} // namespace rdm
