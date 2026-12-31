#include "ui/windows/checksum_dialog.hpp"

#include "ui/layout/complete_summary.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <format>
#include <system_error>
#include <utility>

namespace rdm {
namespace {

constexpr int kWidth = 520;
constexpr int kHeight = 288;
constexpr UINT kWakeMessage = WM_APP + 1;
constexpr std::array kAlgorithms{
    HashAlgorithm::Sha256,
    HashAlgorithm::Sha1,
    HashAlgorithm::Md5,
};
constexpr std::array<const char*, 3> kAlgorithmLabels{"SHA-256", "SHA-1", "MD5"};

} // namespace

struct VerifyChecksumDialog::HashJobState {
    HashJobState(std::filesystem::path input, HashAlgorithm hash_algorithm, HWND target)
        : path(std::move(input)), algorithm(hash_algorithm), hwnd(target) {}

    const std::filesystem::path path;
    const HashAlgorithm algorithm;
    std::atomic<bool> cancel{false};
    std::mutex mutex;
    HWND hwnd;
    double progress{0.0};
    std::optional<Result<std::string>> result;
};

VerifyChecksumDialog::~VerifyChecksumDialog() noexcept {
    Close();
    worker_.request_stop();
}

bool VerifyChecksumDialog::Open(HWND owner, bool dark_title_bar, const DownloadRecord& record) {
    if (record.state != TaskState::Completed) {
        return false;
    }
    if (IsOpen()) {
        host_.Window().ShowAndRestore();
        return true;
    }
    path_ = record.final_path;
    filename_ = record.filename.empty() ? record.url : record.filename;
    size_label_ = FormatBytes(record.total_size.value_or(record.downloaded_bytes));
    compare_.SetText(record.checksum);
    algorithm_index_ = 0;
    if (const auto colon = record.checksum.find(':'); colon != std::string::npos) {
        if (const auto algorithm =
                ParseHashAlgorithm(std::string_view(record.checksum).substr(0, colon))) {
            algorithm_index_ = static_cast<std::size_t>(std::ranges::find(kAlgorithms, *algorithm) -
                                                        kAlgorithms.begin());
        }
    }
    algorithm_.Close();
    pressed_ = Field::None;
    keyboard_focus_ = false;
    mouse_x_ = mouse_y_ = -1.0F;
    Focus(Field::Algorithm, false);

    host_.SetClearColor(palette_.bg_surface);
    HostRenderCallbacks render;
    render.on_render = [this](SkCanvas* canvas, float width, float height) {
        RenderOffscreen(canvas, width, height);
    };
    Win32WindowOptions options;
    options.is_main_window = false;
    options.resizable = false;
    options.minimize_box = false;
    options.maximize_box = false;
    options.dark_title_bar = dark_title_bar;
    options.owner = owner;
    if (!host_.Create(L"Verify Checksum", kWidth, kHeight, WindowCallbacks(), std::move(render),
                      options)) {
        return false;
    }
    if (owner != nullptr) {
        const HWND root = GetAncestor(owner, GA_ROOTOWNER);
        if (IsWindowEnabled(owner) != FALSE) {
            disabled_owner_ = owner;
            EnableWindow(owner, FALSE);
        }
        if (root != nullptr && root != owner && IsWindowEnabled(root) != FALSE) {
            disabled_root_ = root;
            EnableWindow(root, FALSE);
        }
        SetActiveWindow(host_.Window().Hwnd());
    }
    host_.Window().ResetCursorTimer(530);
    StartHash();
    return true;
}

void VerifyChecksumDialog::Close() noexcept {
    CancelHash();
    RestoreOwners();
    host_.Destroy();
}

void VerifyChecksumDialog::RestoreOwners() noexcept {
    for (const HWND window :
         {std::exchange(disabled_root_, nullptr), std::exchange(disabled_owner_, nullptr)}) {
        if (window != nullptr && IsWindow(window) != FALSE) {
            EnableWindow(window, TRUE);
        }
    }
}

void VerifyChecksumDialog::UpdatePalette(const ThemePalette& palette,
                                         bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

Win32Callbacks VerifyChecksumDialog::WindowCallbacks() {
    Win32Callbacks cb;
    cb.on_close_requested = [this] {
        Close();
        return true;
    };
    cb.on_destroyed = [this] {
        CancelHash();
        RestoreOwners();
    };
    cb.on_wake = [this] { PollHash(); };
    cb.on_cursor_tick = [this] { CursorTick(); };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (auto* input = Input(focus_); input != nullptr && input->mouse_selecting) {
            (void)HandleTextInputMouseMove(*input, FieldRect(focus_), InputFont(focus_), x, false,
                                           true);
        }
        const bool text = !algorithm_.open && (FieldRect(Field::Computed).contains(x, y) ||
                                               FieldRect(Field::Compare).contains(x, y));
        host_.Window().SetCursorShape(text ? CursorShape::IBeam : CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_leave = [this] {
        mouse_x_ = mouse_y_ = -1.0F;
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this] {
        pressed_ = Field::None;
        if (auto* input = Input(focus_)) {
            input->mouse_selecting = false;
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton button, bool down, float x, float y, bool, bool shift) {
        if (button != MouseButton::Left) {
            return;
        }
        if (down) {
            MouseDown(x, y, shift);
        } else {
            MouseUp(x, y);
        }
        host_.RequestRedraw();
    };
    cb.on_key = [this](std::uint32_t key, bool down, bool ctrl, bool shift, bool) {
        if (down) {
            Key(key, ctrl, shift);
            host_.RequestRedraw();
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        if (focus_ == Field::Compare && cp >= 0x20U && cp != 0x7FU) {
            compare_.InsertChar(cp);
            cursor_visible_ = true;
            host_.RequestRedraw();
        }
    };
    return cb;
}

void VerifyChecksumDialog::CursorTick() noexcept {
    const bool has_input = Input(focus_) != nullptr;
    if (has_input) {
        cursor_visible_ = !cursor_visible_;
    }
    const bool copy_expired = copied_until_ != std::chrono::steady_clock::time_point{} &&
                              std::chrono::steady_clock::now() >= copied_until_;
    if (copy_expired) {
        copied_until_ = {};
    }
    if (has_input || copy_expired) {
        host_.RequestRedraw();
    }
}

void VerifyChecksumDialog::StartHash() {
    CancelHash();
    computed_.SetText("");
    computed_.placeholder = "Calculating...";
    hash_error_.clear();
    progress_ = 0.0;
    copied_until_ = {};
    if (path_.empty()) {
        computed_.placeholder.clear();
        hash_error_ = "The completed file path is unavailable.";
        host_.RequestRedraw();
        return;
    }
    try {
        if (!worker_.joinable()) {
            worker_ = std::jthread([this](const std::stop_token& stop) { WorkerLoop(stop); });
        }
    } catch (const std::system_error&) {
        computed_.placeholder.clear();
        hash_error_ = "Could not start checksum calculation.";
        host_.RequestRedraw();
        return;
    }
    current_job_ = std::make_shared<HashJobState>(path_, kAlgorithms.at(algorithm_index_),
                                                  host_.Window().Hwnd());
    {
        std::scoped_lock lock(queue_mutex_);
        pending_job_ = current_job_;
    }
    hashing_ = true;
    queue_changed_.notify_one();
    host_.RequestRedraw();
}

void VerifyChecksumDialog::CancelHash() noexcept {
    hashing_ = false;
    if (auto job = std::exchange(current_job_, {})) {
        job->cancel.store(true, std::memory_order_relaxed);
        // Synchronize with posting so a worker cannot wake a window after it has closed.
        std::scoped_lock lock(job->mutex);
        job->hwnd = nullptr;
    }
}

void VerifyChecksumDialog::WorkerLoop(const std::stop_token& stop) {
    while (!stop.stop_requested()) {
        std::shared_ptr<HashJobState> job;
        {
            std::unique_lock lock(queue_mutex_);
            if (!queue_changed_.wait(lock, stop, [this] { return pending_job_ != nullptr; })) {
                return;
            }
            job = std::exchange(pending_job_, {});
        }
        RunHash(*job);
    }
}

void VerifyChecksumDialog::RunHash(HashJobState& job) {
    auto last_post = std::chrono::steady_clock::now();
    auto result = ComputeFileHashHex(job.path, job.algorithm, &job.cancel,
                                     [&](std::uint64_t bytes_read, std::uint64_t total_bytes) {
                                         const auto now = std::chrono::steady_clock::now();
                                         if (now - last_post < std::chrono::milliseconds(100)) {
                                             return;
                                         }
                                         last_post = now;
                                         std::scoped_lock lock(job.mutex);
                                         if (job.hwnd != nullptr) {
                                             job.progress =
                                                 total_bytes == 0
                                                     ? 0.0
                                                     : static_cast<double>(bytes_read) /
                                                           static_cast<double>(total_bytes);
                                             PostMessageW(job.hwnd, kWakeMessage, 0, 0);
                                         }
                                     });
    std::scoped_lock lock(job.mutex);
    if (job.hwnd != nullptr) {
        job.result = std::move(result);
        PostMessageW(job.hwnd, kWakeMessage, 0, 0);
    }
}

void VerifyChecksumDialog::PollHash() {
    if (!current_job_) {
        return;
    }
    std::optional<Result<std::string>> result;
    {
        std::scoped_lock lock(current_job_->mutex);
        progress_ = std::clamp(current_job_->progress, 0.0, 1.0);
        result = std::exchange(current_job_->result, {});
    }
    if (result) {
        CancelHash();
        computed_.placeholder.clear();
        if (*result) {
            computed_.SetText(std::move(**result));
            if (focus_ == Field::Computed) {
                computed_.SelectAll();
            }
        } else {
            hash_error_ = std::move(result->error().message);
        }
    }
    host_.RequestRedraw();
}

SkRect VerifyChecksumDialog::FieldRect(Field field) noexcept {
    constexpr float margin = DialogMetrics::kMargin;
    constexpr float input = DialogMetrics::kInputH;
    constexpr float button = DialogMetrics::kButtonH;
    constexpr float right = static_cast<float>(kWidth) - margin;
    constexpr float footer_y =
        static_cast<float>(kHeight) - ((DialogMetrics::kFooterH + button) / 2);
    switch (field) {
    case Field::Algorithm:
        return SkRect::MakeXYWH(112, 76, 156, input);
    case Field::Computed:
        return SkRect::MakeLTRB(112, 120, right - 74, 120 + input);
    case Field::Copy:
        return SkRect::MakeXYWH(right - 66, 120, 66, input);
    case Field::Compare:
        return SkRect::MakeLTRB(112, 172, right, 172 + input);
    case Field::Recalculate:
        return SkRect::MakeXYWH(right - 198, footer_y, 110, button);
    case Field::Close:
        return SkRect::MakeXYWH(right - 80, footer_y, 80, button);
    case Field::None:
        return SkRect::MakeEmpty();
    }
    return SkRect::MakeEmpty();
}

bool VerifyChecksumDialog::Enabled(Field field) const noexcept {
    if (field == Field::Copy) {
        return !computed_.text.empty();
    }
    if (field == Field::Recalculate) {
        return !path_.empty();
    }
    return field != Field::None;
}

TextInputState* VerifyChecksumDialog::Input(Field field) noexcept {
    if (field == Field::Computed) {
        return &computed_;
    }
    if (field == Field::Compare) {
        return &compare_;
    }
    return nullptr;
}

const SkFont& VerifyChecksumDialog::InputFont(Field field) const noexcept {
    return field == Field::Computed ? fonts_.mono : fonts_.ui;
}

void VerifyChecksumDialog::Focus(Field field, bool select_all) {
    if (auto* old = Input(focus_); old != nullptr && focus_ != field) {
        old->Blur();
    }
    focus_ = field;
    if (auto* input = Input(focus_)) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void VerifyChecksumDialog::CycleFocus(bool shift) {
    constexpr auto count = static_cast<unsigned>(Field::Close);
    unsigned index = static_cast<unsigned>(focus_) - 1U;
    for (unsigned step = 0; step < count; ++step) {
        index = (index + (shift ? count - 1 : 1)) % count;
        const auto candidate = static_cast<Field>(index + 1U);
        if (Enabled(candidate)) {
            Focus(candidate, true);
            return;
        }
    }
}

void VerifyChecksumDialog::SelectAlgorithm(std::size_t index) {
    algorithm_.Close();
    if (algorithm_index_ != index) {
        algorithm_index_ = index;
        StartHash();
    }
}

void VerifyChecksumDialog::Activate(Field field) {
    switch (field) {
    case Field::Algorithm:
        algorithm_.options.assign(kAlgorithmLabels.begin(), kAlgorithmLabels.end());
        algorithm_.selected_index = algorithm_index_;
        LayoutDropdownPopup(algorithm_, FromSkRect(FieldRect(field)), kWidth, kHeight);
        return;
    case Field::Copy:
        if (Win32Window::SetClipboardText(host_.Window().Hwnd(), computed_.text)) {
            copied_until_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(1200);
        }
        return;
    case Field::Recalculate:
        StartHash();
        return;
    case Field::Close:
        Close();
        return;
    default:
        return;
    }
}

void VerifyChecksumDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    keyboard_focus_ = true;
    if (key == VK_ESCAPE) {
        if (algorithm_.open) {
            algorithm_.Close();
        } else {
            Close();
        }
        return;
    }
    if (key == VK_TAB) {
        algorithm_.Close();
        CycleFocus(shift);
        return;
    }
    if (algorithm_.open) {
        const auto count = kAlgorithms.size();
        if (key == VK_UP || key == VK_DOWN) {
            algorithm_.selected_index =
                (algorithm_.selected_index + (key == VK_UP ? count - 1 : 1)) % count;
        } else if (key == VK_RETURN || key == VK_SPACE) {
            SelectAlgorithm(algorithm_.selected_index);
        }
        return;
    }
    if (focus_ == Field::Algorithm && (key == VK_UP || key == VK_DOWN)) {
        Activate(focus_);
        return;
    }
    if (Input(focus_) != nullptr) {
        EditKey(key, ctrl, shift);
    } else if ((key == VK_RETURN || key == VK_SPACE) && Enabled(focus_)) {
        Activate(focus_);
    }
}

void VerifyChecksumDialog::EditKey(std::uint32_t key, bool ctrl, bool shift) {
    const bool read_only = focus_ == Field::Computed;
    if (read_only && (key == VK_BACK || key == VK_DELETE ||
                      (ctrl && (key == 'X' || key == 'V' || key == 'Z' || key == 'Y')))) {
        return;
    }
    const HWND hwnd = host_.Window().Hwnd();
    TextInputKeyCallbacks clipboard;
    if (!read_only) {
        clipboard.get_clipboard = [hwnd] { return Win32Window::GetClipboardText(hwnd); };
    }
    clipboard.set_clipboard = [hwnd](std::string_view text) {
        (void)Win32Window::SetClipboardText(hwnd, text);
    };
    if (HandleTextInputKey(read_only ? computed_ : compare_, key, ctrl, shift, clipboard)) {
        cursor_visible_ = true;
    }
}

void VerifyChecksumDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_ = Field::None;
    if (algorithm_.open) {
        if (const auto index = algorithm_.HitTestItem(x, y)) {
            SelectAlgorithm(*index);
            return;
        }
        algorithm_.Close();
        if (FieldRect(Field::Algorithm).contains(x, y)) {
            return;
        }
    }
    for (const auto field : {
             Field::Algorithm,
             Field::Computed,
             Field::Copy,
             Field::Compare,
             Field::Recalculate,
             Field::Close,
         }) {
        const auto rect = FieldRect(field);
        if (!Enabled(field) || !rect.contains(x, y)) {
            continue;
        }
        Focus(field, false);
        if (auto* input = Input(field)) {
            (void)HandleTextInputMouseDown(*input, rect, InputFont(field), x, y, false, true,
                                           shift);
        } else if (field == Field::Algorithm) {
            Activate(field);
        } else {
            pressed_ = field;
        }
        return;
    }
}

void VerifyChecksumDialog::MouseUp(float x, float y) {
    if (auto* input = Input(focus_)) {
        input->mouse_selecting = false;
    }
    const auto field = std::exchange(pressed_, Field::None);
    if (Enabled(field) && FieldRect(field).contains(x, y)) {
        Activate(field);
    }
}

void VerifyChecksumDialog::DrawButton(SkCanvas* canvas, Field field, std::string_view label,
                                      bool primary) const {
    const auto rect = FieldRect(field);
    const bool enabled = Enabled(field);
    const bool hover = enabled && rect.contains(mouse_x_, mouse_y_);
    const bool down = hover && pressed_ == field;
    DrawToolbarButton(canvas, rect, label, fonts_.ui, palette_, hover && !down, down, enabled,
                      primary);
    if (keyboard_focus_ && focus_ == field) {
        DrawFocusRing(canvas, rect, palette_);
    }
}

void VerifyChecksumDialog::DrawComparison(SkCanvas* canvas) const {
    const auto algorithm = kAlgorithms.at(algorithm_index_);
    auto compare = NormalizeHexDigest(compare_.text);
    if (compare.empty()) {
        return;
    }
    auto color = palette_.status_warning;
    std::string status;
    if (const auto colon = compare.find(':'); colon != std::string::npos) {
        const auto prefix = ParseHashAlgorithm(std::string_view(compare).substr(0, colon));
        if (!prefix) {
            status = "Unsupported checksum algorithm";
        } else if (*prefix != algorithm) {
            status = "Checksum algorithm does not match the selection";
        }
        compare = NormalizeHexDigest(std::string_view(compare).substr(colon + 1));
    }
    if (status.empty()) {
        if (!IsValidHexDigest(compare, algorithm)) {
            status = std::format("Expected {} hex characters for {}", HexDigestLength(algorithm),
                                 kAlgorithmLabels.at(algorithm_index_));
        } else if (!computed_.text.empty()) {
            const bool match = compare == computed_.text;
            status = match ? "Match" : "Mismatch";
            color = match ? palette_.status_downloading : palette_.status_error;
        }
    }
    DrawTextBox(canvas, status, fonts_.ui, color, SkRect::MakeXYWH(112, 202, 396, 20),
                TextAlign::Left, false);
}

void VerifyChecksumDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    constexpr float margin = DialogMetrics::kMargin;
    DrawFileBadge(canvas, 34.0F, 12.0F, ResolveFileBadge(filename_, "", palette_), fonts_.ui,
                  palette_, true);
    (void)DrawWrappedTextBox(canvas, filename_, fonts_.ui, palette_.text_primary,
                             SkRect::MakeLTRB(66, 10, width - margin, 45), TextAlign::Left,
                             VerticalAlign::Top);
    DrawTextBox(canvas, size_label_, fonts_.caption, palette_.text_secondary,
                SkRect::MakeLTRB(66, 44, width - margin, 62), TextAlign::Left, false);

    const auto draw_label = [&](Field field, std::string_view label) {
        const auto rect = FieldRect(field);
        DrawTextBox(canvas, label, fonts_.ui, palette_.text_secondary,
                    SkRect::MakeLTRB(margin, rect.top(), rect.left() - 8, rect.bottom()),
                    TextAlign::Left, false);
    };
    draw_label(Field::Algorithm, "Algorithm");
    draw_label(Field::Computed, "Computed hash");
    draw_label(Field::Compare, "Compare with");
    const auto trigger = FieldRect(Field::Algorithm);
    DrawDropdownTrigger(canvas, trigger, kAlgorithmLabels.at(algorithm_index_), fonts_.ui, palette_,
                        trigger.contains(mouse_x_, mouse_y_), algorithm_.open);
    if (keyboard_focus_ && focus_ == Field::Algorithm) {
        DrawFocusRing(canvas, trigger, palette_);
    }
    DrawSearchInput(canvas, FieldRect(Field::Computed), computed_, fonts_.mono, palette_, false,
                    false);
    DrawSearchInput(canvas, FieldRect(Field::Compare), compare_, fonts_.ui, palette_,
                    cursor_visible_, false);
    DrawButton(canvas, Field::Copy,
               std::chrono::steady_clock::now() < copied_until_ ? "Copied" : "Copy", false);
    if (hashing_) {
        const auto field = FieldRect(Field::Computed);
        DrawProgressBar(canvas, SkRect::MakeLTRB(field.left(), 152, field.right(), 156), progress_,
                        palette_.status_downloading, fonts_.caption, palette_, false);
    }
    DrawComparison(canvas);

    DrawClassicDialogFooter(canvas, width, height, palette_, hash_error_, &fonts_.ui,
                            FieldRect(Field::Recalculate).left() - 8.0F);
    DrawButton(canvas, Field::Recalculate, "Recalculate", false);
    DrawButton(canvas, Field::Close, "Close", true);
    DrawDropdownPopup(canvas, algorithm_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
