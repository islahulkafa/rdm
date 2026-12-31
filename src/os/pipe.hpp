#pragma once

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

#include "base/result.hpp"

namespace rdm {

struct PipeCommand {
    enum class Kind : std::uint8_t {
        Show = 0,
        Add = 1,
        Ping = 2,
        Batch = 3,
    };

    Kind kind{Kind::Show};
    std::string url;
    std::string filename;
    std::string referer;
    std::string cookies;
    std::string user_agent;
    bool browser_capture{false};
    std::string category;
    std::string save_dir;
    std::string batch_text;
    bool auto_start{true};
};

inline constexpr std::uint32_t kMaxPipeFrameBytes = 1024U * 1024U;

[[nodiscard]] Result<std::string> EncodeLengthPrefixedFrame(std::string_view payload);
[[nodiscard]] Result<std::uint32_t> DecodeLengthPrefixedLength(
    std::span<const std::uint8_t, 4> header);

[[nodiscard]] std::string EncodePipeCommandJson(const PipeCommand& cmd);
[[nodiscard]] Result<PipeCommand> DecodePipeCommandJson(std::string_view json);

[[nodiscard]] Result<std::string> CurrentUserSidString();
[[nodiscard]] std::wstring BuildUserRestrictedPipeSddl(std::string_view user_sid);
[[nodiscard]] std::wstring DefaultPipeName(bool portable = false);
[[nodiscard]] std::wstring DefaultSingleInstanceMutexName(bool portable = false);

class SingleInstanceMutex {
public:
    SingleInstanceMutex() noexcept = default;
    ~SingleInstanceMutex() noexcept;

    SingleInstanceMutex(const SingleInstanceMutex&) = delete;
    SingleInstanceMutex& operator=(const SingleInstanceMutex&) = delete;

    [[nodiscard]] Result<bool> Acquire(const std::wstring& name);
    void Release() noexcept;

private:
    void* handle_{nullptr};
};

class PipeServer {
public:
    using CommandHandler = std::function<void(PipeCommand)>;

    PipeServer() noexcept;
    ~PipeServer() noexcept;

    PipeServer(const PipeServer&) = delete;
    PipeServer& operator=(const PipeServer&) = delete;

    [[nodiscard]] Result<void> Start(std::wstring pipe_name, CommandHandler handler);
    void Stop() noexcept;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

class PipeClient {
public:
    [[nodiscard]] static Result<void> Send(const std::wstring& pipe_name, const PipeCommand& cmd,
                                           std::uint32_t timeout_ms = 2000);
};

} // namespace rdm
