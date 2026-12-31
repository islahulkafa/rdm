#pragma once

#include "engine/checksum.hpp"
#include "engine/library_store.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/windows/skia_window_host.hpp"
#include "ui/windows/ui_fonts.hpp"

#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>

namespace rdm {

class VerifyChecksumDialog {
public:
    VerifyChecksumDialog(GpuContext& gpu, const UiFonts& fonts,
                         const ThemePalette& palette) noexcept
        : fonts_(fonts), palette_(palette), host_(gpu) {}
    ~VerifyChecksumDialog() noexcept;

    VerifyChecksumDialog(const VerifyChecksumDialog&) = delete;
    VerifyChecksumDialog& operator=(const VerifyChecksumDialog&) = delete;
    VerifyChecksumDialog(VerifyChecksumDialog&&) = delete;
    VerifyChecksumDialog& operator=(VerifyChecksumDialog&&) = delete;

    bool Open(HWND owner, bool dark_title_bar, const DownloadRecord& record);
    void Close() noexcept;
    [[nodiscard]] bool IsOpen() const noexcept { return host_.Window().Hwnd() != nullptr; }

    void UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept;
    void RenderOffscreen(SkCanvas* canvas, float width, float height);

private:
    struct HashJobState;
    enum class Field : std::uint8_t {
        None,
        Algorithm,
        Computed,
        Copy,
        Compare,
        Recalculate,
        Close
    };

    [[nodiscard]] Win32Callbacks WindowCallbacks();
    void StartHash();
    void CancelHash() noexcept;
    void WorkerLoop(const std::stop_token& stop);
    static void RunHash(HashJobState& job);
    void PollHash();
    void RestoreOwners() noexcept;
    void CursorTick() noexcept;

    [[nodiscard]] static SkRect FieldRect(Field field) noexcept;
    [[nodiscard]] bool Enabled(Field field) const noexcept;
    [[nodiscard]] TextInputState* Input(Field field) noexcept;
    [[nodiscard]] const SkFont& InputFont(Field field) const noexcept;
    void Focus(Field field, bool select_all);
    void CycleFocus(bool shift);
    void SelectAlgorithm(std::size_t index);
    void Activate(Field field);
    void Key(std::uint32_t key, bool ctrl, bool shift);
    void EditKey(std::uint32_t key, bool ctrl, bool shift);
    void MouseDown(float x, float y, bool shift);
    void MouseUp(float x, float y);
    void DrawButton(SkCanvas* canvas, Field field, std::string_view label, bool primary) const;
    void DrawComparison(SkCanvas* canvas) const;

    const UiFonts& fonts_;
    ThemePalette palette_;
    SkiaWindowHost host_;
    HWND disabled_owner_{nullptr};
    HWND disabled_root_{nullptr};

    std::filesystem::path path_;
    std::string filename_;
    std::string size_label_;
    TextInputState computed_;
    TextInputState compare_{"", "Optional: paste hex or algorithm:hex"};
    DropdownState algorithm_;
    std::size_t algorithm_index_{0};
    std::string hash_error_;
    double progress_{0.0};
    bool hashing_{false};
    std::chrono::steady_clock::time_point copied_until_{};
    Field focus_{Field::Algorithm};
    Field pressed_{Field::None};
    bool cursor_visible_{true};
    bool keyboard_focus_{false};
    float mouse_x_{-1.0F};
    float mouse_y_{-1.0F};

    std::shared_ptr<HashJobState> current_job_;
    std::mutex queue_mutex_;
    std::condition_variable_any queue_changed_;
    std::shared_ptr<HashJobState> pending_job_;
    std::jthread worker_;
};

} // namespace rdm
