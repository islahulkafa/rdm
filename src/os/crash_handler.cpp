#include "os/crash_handler.hpp"

#include <windows.h>

#include <dbghelp.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <charconv>
#include <cstdint>
#include <expected>
#include <memory>
#include <span>
#include <vector>

namespace rdm {
namespace {

constexpr std::wstring_view kMarkerName = L"last_crash.marker";
constexpr std::size_t kNameBytes = 64;
constexpr std::size_t kSnapshotBytes = 16384;
constexpr std::size_t kNoSnapshot = 2;
constexpr std::size_t kMaxPathChars = 32768;
constexpr DWORD kNoFollow = FILE_FLAG_OPEN_REPARSE_POINT;
constexpr DWORD kDirectoryOrReparse = FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY;

struct FileCloser {
    void operator()(HANDLE handle) const noexcept { CloseHandle(handle); }
};
using File = std::unique_ptr<void, FileCloser>;

File WrapFile(HANDLE handle) noexcept {
    return File{handle == INVALID_HANDLE_VALUE ? nullptr : handle};
}

bool IsPlainFile(HANDLE handle) noexcept {
    BY_HANDLE_FILE_INFORMATION info{};
    return GetFileInformationByHandle(handle, &info) != FALSE && info.nNumberOfLinks == 1 &&
           (info.dwFileAttributes & kDirectoryOrReparse) == 0 &&
           GetFileType(handle) == FILE_TYPE_DISK;
}

std::expected<File, DWORD> OpenPlainFile(const std::filesystem::path& path, DWORD access,
                                         DWORD share = 0) noexcept {
    auto file = WrapFile(
        CreateFileW(path.c_str(), access, share, nullptr, OPEN_EXISTING, kNoFollow, nullptr));
    if (!file) {
        return std::unexpected(GetLastError());
    }
    if (!IsPlainFile(file.get())) {
        return std::unexpected<DWORD>(ERROR_INVALID_DATA);
    }
    return file;
}

File OpenCrashDirectory(const std::filesystem::path& path) noexcept {
    auto dir = WrapFile(CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    kNoFollow | FILE_FLAG_BACKUP_SEMANTICS, nullptr));
    FILE_ATTRIBUTE_TAG_INFO info{};
    if (!dir ||
        GetFileInformationByHandleEx(dir.get(), FileAttributeTagInfo, &info, sizeof(info)) == 0 ||
        (info.FileAttributes & kDirectoryOrReparse) != FILE_ATTRIBUTE_DIRECTORY) {
        return {};
    }
    return dir;
}

std::filesystem::path CrashDirectoryPath(const std::filesystem::path& path) {
    auto normalized = std::filesystem::absolute(path).lexically_normal();
    if (normalized != normalized.root_path() && !normalized.has_filename()) {
        normalized = normalized.parent_path();
    }
    return normalized;
}

bool MarkForDeletion(HANDLE handle) noexcept {
    FILE_DISPOSITION_INFO info{.DeleteFile = TRUE};
    return SetFileInformationByHandle(handle, FileDispositionInfo, &info, sizeof(info)) != FALSE;
}

bool AllDigits(std::wstring_view text) noexcept {
    return std::ranges::all_of(text, [](wchar_t ch) { return ch >= L'0' && ch <= L'9'; });
}

bool IsCrashName(std::wstring_view name, std::wstring_view extension) noexcept {
    constexpr std::size_t kPidOffset = 23;
    if (name.size() < kPidOffset + 1 + extension.size() ||
        name.size() > kPidOffset + 10 + extension.size()) {
        return false;
    }
    return name.starts_with(L"rdm-") && name.at(12) == L'-' && name.substr(19, 4) == L"-pid" &&
           name.ends_with(extension) && AllDigits(name.substr(4, 8)) &&
           AllDigits(name.substr(13, 6)) &&
           AllDigits(name.substr(kPidOffset, name.size() - kPidOffset - extension.size()));
}

std::wstring MarkerLine(std::string_view& text) {
    const auto eol = text.find('\n');
    auto line = text.substr(0, eol);
    text = eol == std::string_view::npos ? std::string_view{} : text.substr(eol + 1);
    if (line.ends_with('\r')) {
        line.remove_suffix(1);
    }
    return {line.begin(), line.end()};
}

std::expected<CrashNotice, DWORD> ParseNotice(const std::filesystem::path& dir,
                                              std::string_view text) {
    const auto dump = MarkerLine(text);
    const auto log = MarkerLine(text);
    if (!text.empty() || !IsCrashName(dump, L".dmp") || !IsCrashName(log, L".log") ||
        std::wstring_view(dump).substr(0, dump.size() - 4) !=
            std::wstring_view(log).substr(0, log.size() - 4)) {
        return std::unexpected<DWORD>(ERROR_INVALID_DATA);
    }

    CrashNotice notice{.dump_path = dir / dump, .log_path = dir / log};
    constexpr DWORD kShare = FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE;
    const auto dump_file = OpenPlainFile(notice.dump_path, GENERIC_READ, kShare);
    if (!dump_file) {
        return std::unexpected(dump_file.error());
    }
    const auto log_file = OpenPlainFile(notice.log_path, GENERIC_READ, kShare);
    if (!log_file) {
        return std::unexpected(log_file.error());
    }
    return notice;
}

std::expected<CrashNotice, DWORD> ReadNotice(HANDLE marker, const std::filesystem::path& dir) {
    std::array<char, 2 * kNameBytes> contents{};
    DWORD bytes_read = 0;
    if (ReadFile(marker, contents.data(), static_cast<DWORD>(contents.size()), &bytes_read,
                 nullptr) == FALSE) {
        return std::unexpected(GetLastError());
    }
    if (bytes_read == contents.size()) {
        return std::unexpected<DWORD>(ERROR_INVALID_DATA);
    }
    return ParseNotice(dir, {contents.data(), bytes_read});
}

std::expected<CrashNotice, DWORD> PeekNotice(const std::filesystem::path& dir) {
    const auto marker =
        OpenPlainFile(dir / kMarkerName, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE);
    if (!marker) {
        return std::unexpected(marker.error());
    }
    return ReadNotice(marker->get(), dir);
}

bool RetryNoticeLater(DWORD error) noexcept {
    return error == ERROR_SHARING_VIOLATION || error == ERROR_LOCK_VIOLATION ||
           error == ERROR_DELETE_PENDING;
}

bool WriteText(HANDLE file, std::string_view text) noexcept {
    DWORD written = 0;
    return WriteFile(file, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) !=
               FALSE &&
           written == text.size();
}

// All callers use bounded input; fail closed if a future format exceeds the buffer.
class CrashText {
public:
    void Append(std::string_view text) noexcept {
        if (text.size() > bytes_.size() - length_) {
            valid_ = false;
            return;
        }
        std::ranges::copy(text, bytes_.begin() + static_cast<std::ptrdiff_t>(length_));
        length_ += text.size();
    }

    void AppendNumber(std::uint64_t number, std::size_t width = 0, int base = 10) noexcept {
        std::array<char, 20> digits{};
        const auto [end, error] =
            std::to_chars(digits.data(), digits.data() + digits.size(), number, base);
        if (error != std::errc{}) {
            valid_ = false;
            return;
        }
        const auto size = static_cast<std::size_t>(end - digits.data());
        constexpr std::string_view kZeroes = "0000";
        if (width > size) {
            Append(kZeroes.substr(0, width - size));
        }
        Append({digits.data(), size});
    }

    [[nodiscard]] std::string_view Text() const noexcept {
        return valid_ ? std::string_view{bytes_.data(), length_} : std::string_view{};
    }

private:
    std::array<char, 256> bytes_{};
    std::size_t length_ = 0;
    bool valid_ = true;
};

class FlagClaim {
public:
    explicit FlagClaim(std::atomic_flag& flag) noexcept
        : flag_(flag), acquired_(!flag_.test_and_set(std::memory_order_acquire)) {}
    ~FlagClaim() {
        if (acquired_) {
            flag_.clear(std::memory_order_release);
        }
    }
    FlagClaim(const FlagClaim&) = delete;
    FlagClaim& operator=(const FlagClaim&) = delete;
    FlagClaim(FlagClaim&&) = delete;
    FlagClaim& operator=(FlagClaim&&) = delete;
    [[nodiscard]] explicit operator bool() const noexcept { return acquired_; }

private:
    std::atomic_flag& flag_;
    bool acquired_;
};

struct SnapshotSlot {
    std::atomic_flag claimed;
    std::array<char, kSnapshotBytes> bytes{};
    std::size_t length = 0;
};

enum class HandlerPhase : std::uint8_t { Disabled, Configuring, Ready, Handling };
using WriteDump = decltype(&MiniDumpWriteDump);

struct HandlerState {
    std::atomic<HandlerPhase> phase = HandlerPhase::Disabled;
    std::atomic_flag snapshot_writer;
    std::atomic<std::size_t> active_snapshot = kNoSnapshot;
    std::array<SnapshotSlot, kNoSnapshot> snapshots{};
    std::array<wchar_t, kMaxPathChars> path{};
    std::array<wchar_t, kMaxPathChars> marker_path{};
    std::size_t path_length = 0;
    std::array<char, 64> version{};
    std::size_t version_length = 0;
    WriteDump write_dump = nullptr;
    LPTOP_LEVEL_EXCEPTION_FILTER previous_filter = nullptr;
    HANDLE directory = nullptr;
};

HandlerState& State() noexcept {
    static constinit HandlerState state;
    return state;
}

static_assert(std::atomic<HandlerPhase>::is_always_lock_free);
static_assert(std::atomic<std::size_t>::is_always_lock_free);

void SetFilename(HandlerState& state, std::string_view stem, std::string_view suffix) noexcept {
    auto out = state.path.begin() + static_cast<std::ptrdiff_t>(state.path_length);
    const auto widen = [](char ch) { return static_cast<wchar_t>(static_cast<unsigned char>(ch)); };
    out = std::ranges::transform(stem, out, widen).out;
    out = std::ranges::transform(suffix, out, widen).out;
    *out = L'\0';
}

File CreateCrashFile(HandlerState& state, std::string_view stem, std::string_view suffix) noexcept {
    SetFilename(state, stem, suffix);
    return WrapFile(CreateFileW(state.path.data(), GENERIC_WRITE | DELETE, 0, nullptr, CREATE_NEW,
                                FILE_ATTRIBUTE_NORMAL, nullptr));
}

CrashText CrashStem() noexcept {
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    CrashText stem;
    stem.Append("rdm-");
    stem.AppendNumber(utc.wYear, 4);
    stem.AppendNumber(utc.wMonth, 2);
    stem.AppendNumber(utc.wDay, 2);
    stem.Append("-");
    stem.AppendNumber(utc.wHour, 2);
    stem.AppendNumber(utc.wMinute, 2);
    stem.AppendNumber(utc.wSecond, 2);
    stem.Append("-pid");
    stem.AppendNumber(GetCurrentProcessId());
    return stem;
}

bool WriteLogSnapshot(HandlerState& state, HANDLE log) noexcept {
    // An older index may race the publisher; only read a slot once it is pinned.
    for (int attempt = 0; attempt < 2; ++attempt) {
        const auto index = state.active_snapshot.load(std::memory_order_acquire);
        if (index == kNoSnapshot) {
            return true;
        }
        auto& slot = state.snapshots.at(index);
        const FlagClaim claim(slot.claimed);
        if (claim) {
            return WriteText(log, {slot.bytes.data(), slot.length});
        }
    }
    return true;
}

bool WriteCrashLog(HandlerState& state, HANDLE log, const EXCEPTION_POINTERS* exception,
                   DWORD thread) noexcept {
    CrashText header;
    header.Append("RDM ");
    header.Append({state.version.data(), state.version_length});
    header.Append("\r\nThread: ");
    header.AppendNumber(thread);
    if (exception != nullptr && exception->ExceptionRecord != nullptr) {
        header.Append("\r\nException: 0x");
        header.AppendNumber(exception->ExceptionRecord->ExceptionCode, 0, 16);
        header.Append(" at 0x");
        header.AppendNumber(
            std::bit_cast<std::uintptr_t>(exception->ExceptionRecord->ExceptionAddress), 0, 16);
    }
    header.Append("\r\n\r\nRecent session log:\r\n");
    return WriteText(log, header.Text()) && WriteLogSnapshot(state, log);
}

void PublishNotice(HandlerState& state, std::string_view stem) noexcept {
    constexpr std::string_view kTempSuffix = ".marker.tmp";
    auto marker = CreateCrashFile(state, stem, kTempSuffix);
    if (!marker) {
        return;
    }
    CrashText body;
    body.Append(stem);
    body.Append(".dmp\r\n");
    body.Append(stem);
    body.Append(".log\r\n");
    if (!WriteText(marker.get(), body.Text())) {
        MarkForDeletion(marker.get());
        return;
    }
    marker.reset();
    // Independent GUI/CLI instances use distinct temporary names and publish complete pairs only.
    if (MoveFileExW(state.path.data(), state.marker_path.data(), MOVEFILE_REPLACE_EXISTING) == 0) {
        DeleteFileW(state.path.data());
    }
}

LONG WINAPI HandleCrash(EXCEPTION_POINTERS* exception) noexcept {
    auto& state = State();
    auto ready = HandlerPhase::Ready;
    // Only one invocation may use the immutable installed configuration and crash scratch buffer.
    if (!state.phase.compare_exchange_strong(ready, HandlerPhase::Handling,
                                             std::memory_order_acq_rel)) {
        return EXCEPTION_CONTINUE_SEARCH;
    }

    const auto filename = CrashStem();
    const auto stem = filename.Text();
    auto dump = CreateCrashFile(state, stem, ".dmp");
    if (!dump) {
        return EXCEPTION_CONTINUE_SEARCH;
    }
    auto log = CreateCrashFile(state, stem, ".log");
    const DWORD thread = GetCurrentThreadId();
    MINIDUMP_EXCEPTION_INFORMATION info{
        .ThreadId = thread,
        .ExceptionPointers = exception,
        .ClientPointers = FALSE,
    };
    if (!log || !WriteCrashLog(state, log.get(), exception, thread) ||
        state.write_dump(GetCurrentProcess(), GetCurrentProcessId(), dump.get(), MiniDumpNormal,
                         exception != nullptr ? &info : nullptr, nullptr, nullptr) == FALSE) {
        MarkForDeletion(dump.get());
        if (log) {
            MarkForDeletion(log.get());
        }
        return EXCEPTION_CONTINUE_SEARCH;
    }
    dump.reset();
    log.reset();
    PublishNotice(state, stem);
    return EXCEPTION_CONTINUE_SEARCH;
}

WriteDump ResolveDumpWriter() noexcept {
    // Load during installation with a system-only search path. Keep DbgHelp resident for the
    // process.
    static const auto writer = [] noexcept -> WriteDump {
        const HMODULE module =
            LoadLibraryExW(L"dbghelp.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (module == nullptr) {
            return nullptr;
        }
        const FARPROC proc = GetProcAddress(module, "MiniDumpWriteDump");
        if (proc == nullptr) {
            FreeLibrary(module);
            return nullptr;
        }
        WriteDump fn = nullptr;
        static_assert(sizeof(fn) == sizeof(proc));
        // Convert GetProcAddress's generic pointer to the signature declared by DbgHelp.
        const auto source = std::as_bytes(std::span{&proc, 1});
        auto destination = std::as_writable_bytes(std::span{&fn, 1});
        std::ranges::copy(source, destination.begin());
        return fn;
    }();
    return writer;
}

bool ConfigureCrashPath(HandlerState& state, HANDLE dir) noexcept {
    auto length = static_cast<std::size_t>(
        GetFinalPathNameByHandleW(dir, state.path.data(), static_cast<DWORD>(state.path.size()),
                                  FILE_NAME_NORMALIZED | VOLUME_NAME_DOS));
    if (length == 0 || length >= state.path.size() - kNameBytes) {
        return false;
    }
    state.path.at(length++) = L'\\';
    state.path_length = length;
    auto end = std::ranges::copy_n(state.path.begin(), static_cast<std::ptrdiff_t>(length),
                                   state.marker_path.begin())
                   .out;
    *std::ranges::copy(kMarkerName, end).out = L'\0';
    return true;
}

bool ConfigureHandler(HandlerState& state, const std::filesystem::path& state_dir,
                      std::string_view app_version) {
    if (state_dir.empty()) {
        return false;
    }
    const auto dir_path = CrashDirectoryPath(state_dir / L"crashes");
    std::error_code ec;
    std::filesystem::create_directories(dir_path, ec);
    if (ec) {
        return false;
    }
    auto dir = OpenCrashDirectory(dir_path);
    if (!dir || !ConfigureCrashPath(state, dir.get())) {
        return false;
    }
    PruneCrashDirectory(dir_path);
    state.write_dump = ResolveDumpWriter();
    if (state.write_dump == nullptr) {
        return false;
    }
    state.version_length = std::min(app_version.size(), state.version.size());
    std::ranges::copy(app_version.substr(0, state.version_length), state.version.begin());
    state.active_snapshot.store(kNoSnapshot, std::memory_order_relaxed);
    state.directory = dir.release();
    state.previous_filter = SetUnhandledExceptionFilter(&HandleCrash);
    return true;
}

std::vector<std::filesystem::path> ListCrashDumps(const std::filesystem::path& dir) {
    std::vector<std::filesystem::path> dumps;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
        const auto name = entry.path().filename();
        if (IsCrashName(name.native(), L".dmp")) {
            dumps.push_back(entry.path());
        }
    }
    std::ranges::sort(dumps, std::ranges::greater{});
    return dumps;
}

void PruneCrashPairs(const std::filesystem::path& dir, const std::filesystem::path& preserved_dump,
                     std::size_t keep_latest) {
    for (const auto& dump_path : ListCrashDumps(dir)) {
        if (dump_path == preserved_dump) {
            continue;
        }
        auto log_path = dump_path;
        log_path.replace_extension(L".log");
        const auto dump = OpenPlainFile(dump_path, DELETE | FILE_READ_ATTRIBUTES);
        const auto log = OpenPlainFile(log_path, DELETE | FILE_READ_ATTRIBUTES);
        if (!dump || !log) {
            continue;
        }
        if (keep_latest != 0) {
            --keep_latest;
        } else if (MarkForDeletion(dump->get())) {
            MarkForDeletion(log->get());
        }
    }
}

} // namespace

void InstallCrashHandler(const std::filesystem::path& state_dir,
                         std::string_view app_version) noexcept {
    auto& state = State();
    const FlagClaim writer(state.snapshot_writer);
    auto disabled = HandlerPhase::Disabled;
    if (!writer || !state.phase.compare_exchange_strong(disabled, HandlerPhase::Configuring,
                                                        std::memory_order_acq_rel)) {
        return;
    }
    try {
        if (ConfigureHandler(state, state_dir, app_version)) {
            state.phase.store(HandlerPhase::Ready, std::memory_order_release);
            return;
        }
    } catch (...) {
        state.phase.store(HandlerPhase::Disabled, std::memory_order_release);
        return;
    }
    state.phase.store(HandlerPhase::Disabled, std::memory_order_release);
}

void UpdateCrashLogSnapshot(std::string_view redacted_recent_logs) noexcept {
    auto& state = State();
    const FlagClaim writer(state.snapshot_writer);
    if (!writer || state.phase.load(std::memory_order_acquire) != HandlerPhase::Ready) {
        return;
    }
    const std::size_t index = state.active_snapshot.load(std::memory_order_relaxed) == 0 ? 1 : 0;
    auto& slot = state.snapshots.at(index);
    {
        const FlagClaim claim(slot.claimed);
        if (!claim) {
            return;
        }
        auto text = redacted_recent_logs.substr(
            redacted_recent_logs.size() - std::min(redacted_recent_logs.size(), slot.bytes.size()));
        while (!text.empty() && (static_cast<unsigned char>(text.front()) & 0xC0U) == 0x80U) {
            text.remove_prefix(1);
        }
        std::ranges::copy(text, slot.bytes.begin());
        slot.length = text.size();
    }
    state.active_snapshot.store(index, std::memory_order_release);
}

void UninstallCrashHandler() noexcept {
    auto& state = State();
    auto ready = HandlerPhase::Ready;
    if (!state.phase.compare_exchange_strong(ready, HandlerPhase::Configuring,
                                             std::memory_order_acq_rel)) {
        return;
    }
    SetUnhandledExceptionFilter(state.previous_filter);
    CloseHandle(state.directory);
    state.phase.store(HandlerPhase::Disabled, std::memory_order_release);
}

void PruneCrashDirectory(const std::filesystem::path& crashes_dir,
                         std::size_t keep_latest) noexcept {
    if (crashes_dir.empty()) {
        return;
    }
    try {
        const auto dir_path = CrashDirectoryPath(crashes_dir);
        const auto dir = OpenCrashDirectory(dir_path);
        if (!dir) {
            return;
        }
        const auto pending =
            keep_latest != 0
                ? PeekNotice(dir_path)
                : std::expected<CrashNotice, DWORD>{std::unexpected<DWORD>{ERROR_FILE_NOT_FOUND}};
        if (!pending && RetryNoticeLater(pending.error())) {
            return;
        }
        if (pending) {
            --keep_latest;
        }
        PruneCrashPairs(dir_path, pending ? pending->dump_path : std::filesystem::path{},
                        keep_latest);
    } catch (...) {
        // Retention is best effort; diagnostics must not prevent application startup.
        return;
    }
}

std::optional<CrashNotice> ConsumeNewCrashNotice(const std::filesystem::path& state_dir) noexcept {
    if (state_dir.empty()) {
        return std::nullopt;
    }
    try {
        const auto dir_path = CrashDirectoryPath(state_dir / L"crashes");
        const auto dir = OpenCrashDirectory(dir_path);
        if (!dir) {
            return std::nullopt;
        }
        const auto file = OpenPlainFile(dir_path / kMarkerName, GENERIC_READ | DELETE);
        if (!file) {
            return std::nullopt;
        }
        auto notice = ReadNotice(file->get(), dir_path);
        if (!notice && RetryNoticeLater(notice.error())) {
            return std::nullopt;
        }
        if (!MarkForDeletion(file->get()) || !notice) {
            return std::nullopt;
        }
        return std::move(*notice);
    } catch (...) {
        return std::nullopt;
    }
}

} // namespace rdm
