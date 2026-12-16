#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

struct ContentRangeInfo {
    std::uint64_t begin{0};
    std::uint64_t end{0}; // half-open
    std::optional<std::uint64_t> total;
    bool is_unsatisfiable{false};
};

struct CaseInsensitiveLess {
    using is_transparent = void;
    bool operator()(std::string_view a, std::string_view b) const noexcept;
};

struct HttpResponseHead {
    int status_code{0};
    std::string reason;
    std::map<std::string, std::string, CaseInsensitiveLess> headers;
    std::optional<std::uint64_t> content_length;
    std::optional<ContentRangeInfo> content_range;
    bool chunked{false};
    bool connection_close{false};

    [[nodiscard]] std::string_view Header(std::string_view name) const noexcept;
};

class HttpResponseParser {
public:
    static constexpr std::size_t kMaxHeaderBytes = 64ULL * 1024ULL;
    static constexpr std::size_t kMaxHeaderCount = 256;

    enum class State { NeedMore, HeadersComplete };

    struct FeedResult {
        State state{State::NeedMore};
        std::size_t consumed{0};
    };

    void Reset();
    [[nodiscard]] Result<FeedResult> Feed(std::span<const std::byte> data);
    [[nodiscard]] const HttpResponseHead& Head() const noexcept { return head_; }

private:
    [[nodiscard]] Result<void> ParseHeaderBlock(std::string_view block);

    std::string buffer_;
    HttpResponseHead head_;
    bool complete_{false};
};

[[nodiscard]] Result<ContentRangeInfo> ParseContentRange(std::string_view value);
[[nodiscard]] std::optional<std::uint32_t> ParseRetryAfterSeconds(std::string_view value) noexcept;

} // namespace rdm
