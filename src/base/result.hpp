#pragma once

#include <expected>
#include <format>
#include <source_location>
#include <string>
#include <utility>

namespace rdm {

enum class ErrorCode {
    InvalidArgument,
    ParseError,
    OutOfRange,
    IoError,
    NetworkError,
    TlsError,
    ProtocolError,
    HttpStatus,
    RangeNotSupported,
    ResourceChanged,
    DiskFull,
    HashMismatch,
    Timeout,
    Cancelled,
    NotFound,
    PermissionDenied,
    InternalFault
};

struct Error {
    ErrorCode code{ErrorCode::InternalFault};
    std::string message;
    int detail_code{0};
    std::source_location location;

    Error(ErrorCode c, std::string msg, int detail = 0,
          std::source_location loc = std::source_location::current())
        : code(c), message(std::move(msg)), detail_code(detail), location(loc) {}

    [[nodiscard]] std::string ToString() const {
        if (detail_code != 0) {
            return std::format("[{}:{}] in '{}': error {} ({}): {}", location.file_name(),
                               location.line(), location.function_name(), static_cast<int>(code),
                               detail_code, message);
        }
        return std::format("[{}:{}] in '{}': error {}: {}", location.file_name(), location.line(),
                           location.function_name(), static_cast<int>(code), message);
    }
};

template <typename T>
using Result = std::expected<T, Error>;

[[nodiscard]] inline std::unexpected<Error> MakeError(
    ErrorCode code, std::string message, int detail = 0,
    std::source_location loc = std::source_location::current()) {
    return std::unexpected<Error>(Error(code, std::move(message), detail, loc));
}

} // namespace rdm
