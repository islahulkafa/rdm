#include "ui/windows/progress_window.hpp"

#include "base/utf.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/widgets/segment_map.hpp"
#include "ui/widgets/widgets.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <utility>
#include <windows.h>

namespace rdm {
namespace {

constexpr std::array<std::uint64_t, 5> kSpeedPresets{
    0ULL, 256ULL * 1024ULL, 1024ULL * 1024ULL, 5ULL * 1024ULL * 1024ULL, 10ULL * 1024ULL * 1024ULL,
};

[[nodiscard]] std::string_view StateLabel(TaskState s) noexcept {
    switch (s) {
    case TaskState::Queued:
        return "Queued";
    case TaskState::Starting:
        return "Connecting...";
    case TaskState::Downloading:
        return "Downloading";
    case TaskState::Paused:
        return "Paused";
    case TaskState::Verifying:
        return "Verifying checksum";
    case TaskState::Completed:
        return "Completed";
    case TaskState::Failed:
        return "Failed";
    case TaskState::Cancelled:
        return "Cancelled";
    }
    return "Unknown";
}

[[nodiscard]] ColorRgba StateColor(TaskState s, const ThemePalette& p) noexcept {
    switch (s) {
    case TaskState::Downloading:
    case TaskState::Starting:
        return p.status_downloading;
    case TaskState::Completed:
        return p.status_completed;
    case TaskState::Paused:
    case TaskState::Queued:
        return p.status_paused;
    case TaskState::Verifying:
        return p.status_warning;
    case TaskState::Failed:
    case TaskState::Cancelled:
        return p.status_error;
    }
    return p.text_secondary;
}

} // namespace

ProgressWindow::~ProgressWindow() noexcept { Close(); }

bool ProgressWindow::Open(HWND owner, bool dark_title_bar, const DownloadItemSnapshot& initial,
                          ClosedCallback on_closed) {
    item_ = initial;
    on_closed_ = std::move(on_closed);
    chart_.Clear();
    last_paint_ = std::chrono::steady_clock::now();

    engine_.SubscribeDetail(id_, true);
    subscribed_ = true;

    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool) {
        if (btn != MouseButton::Left) {
            return;
        }
        const auto control = layout_.HitTest(x, y);
        if (down) {
            pressed_ = ProgressControl::None;
            if (limits_.open) {
                if (const auto index = limits_.HitTestItem(x, y)) {
                    ApplyLimit(*index);
                }
                limits_.Close();
            } else if (layout_.Enabled(control, item_)) {
                pressed_ = control;
                focus_ = control;
            }
        } else if (std::exchange(pressed_, ProgressControl::None) == control) {
            Activate(control);
        }
        host_.RequestRedraw();
    };
    cb.on_key = [this](std::uint32_t key, bool down, bool, bool shift, bool) {
        if (down) {
            HandleKey(key, shift);
            host_.RequestRedraw();
        }
    };
    cb.on_destroyed = [this] {
        if (subscribed_) {
            engine_.SubscribeDetail(id_, false);
            subscribed_ = false;
        }
        if (on_closed_) {
            auto cb_fn = std::move(on_closed_);
            cb_fn(id_);
        }
    };

    HostRenderCallbacks rcb;
    rcb.on_render = [this](SkCanvas* canvas, float w, float h) { RenderOffscreen(canvas, w, h); };

    Win32WindowOptions opts;
    opts.is_main_window = false;
    opts.resizable = false;
    opts.minimize_box = true;
    opts.maximize_box = false;
    opts.dark_title_bar = dark_title_bar;
    opts.owner = owner;

    layout_ = {};
    focus_ = ProgressControl::None;
    pressed_ = ProgressControl::None;
    limits_ = {};
    for (const auto speed : kSpeedPresets) {
        limits_.options.emplace_back(speed == 0 ? "Unlimited" : FormatSpeed(speed));
    }
    const bool created = host_.Create(
        Utf8ToWide(ProgressTitle(item_)).value_or(L"Download Progress"),
        ProgressLayout::kWidth, layout_.Height(), std::move(cb), std::move(rcb), opts);
    if (created && owner == nullptr) {
        host_.Window().ShowAndRestore();
    }
    return created;
}

void ProgressWindow::Close() noexcept {
    if (subscribed_) {
        engine_.SubscribeDetail(id_, false);
        subscribed_ = false;
    }
    host_.Destroy();
}

void ProgressWindow::UpdateFromSnapshot(const DownloadItemSnapshot& item, bool force) {
    const bool state_changed = (item.state != item_.state);
    item_ = item;
    if (item_.state == TaskState::Downloading) {
        chart_.PushSample(item_.speed_bps);
    }

    if (!ConfirmProgressCancel(item_)) {
        layout_.confirming_cancel = false;
    }
    if (!layout_.Enabled(ProgressControl::Limit, item_)) {
        limits_.Close();
    }
    if (const auto wt = Utf8ToWide(ProgressTitle(item_))) {
        host_.Window().SetWindowTitle(*wt);
    }

    if (!host_.Window().IsVisible()) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    if (force || state_changed ||
        (now - last_paint_) >= std::chrono::milliseconds(250)) {
        last_paint_ = now;
        host_.RequestRedraw();
    }
}

void ProgressWindow::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void ProgressWindow::ApplyLimit(std::size_t index) {
    if (index < kSpeedPresets.size() && layout_.Enabled(ProgressControl::Limit, item_)) {
        const auto speed = kSpeedPresets.at(index);
        if (engine_.SetDownloadSpeedLimit(id_, speed)) {
            item_.speed_limit_bps = speed;
        }
    }
    limits_.Close();
}

void ProgressWindow::Activate(ProgressControl control) {
    using enum ProgressControl;
    if (!layout_.Enabled(control, item_)) {
        return;
    }
    if (layout_.confirming_cancel) {
        layout_.confirming_cancel = false;
        if (control == Cancel) {
            return;
        }
        if (control == Toggle) {
            if (engine_.Cancel(id_, false)) {
                Close();
            }
            return;
        }
    }
    switch (control) {
    case Details:
        layout_.expanded = !layout_.expanded;
        host_.Window().ResizeClient(ProgressLayout::kWidth, layout_.Height());
        break;
    case Toggle: {
        const bool resume = item_.state == TaskState::Paused || item_.state == TaskState::Failed;
        const auto result = resume ? engine_.Resume(id_) : engine_.Pause(id_);
        if (!result) {
            item_.error_message = result.error().message;
        }
        break;
    }
    case Decrease:
    case Increase: {
        const auto next = control == Increase ? item_.max_connections + 1U : item_.max_connections - 1U;
        if (engine_.SetDownloadMaxConnections(id_, next)) {
            item_.max_connections = next;
        }
        break;
    }
    case Limit: {
        const auto preset = std::ranges::find(kSpeedPresets, item_.speed_limit_bps);
        limits_.selected_index = preset == kSpeedPresets.end() ? 0U :
            static_cast<std::size_t>(std::distance(kSpeedPresets.begin(), preset));
        LayoutDropdownPopup(limits_, ProgressLayout::Bounds(Limit), ProgressLayout::kWidth,
                            ProgressLayout::kExpanded);
        break;
    }
    case Cancel:
        if (ConfirmProgressCancel(item_)) {
            layout_.confirming_cancel = true;
        } else if (engine_.Cancel(id_, false)) {
            Close();
        }
        break;
    case Hide:
        Close();
        break;
    case None:
        break;
    }
}

void ProgressWindow::HandleKey(std::uint32_t key, bool shift) {
    if (limits_.open) {
        auto& index = limits_.selected_index;
        switch (key) {
        case VK_UP:
            index = index == 0 ? 0 : index - 1;
            break;
        case VK_DOWN:
            index = std::min(index + 1, kSpeedPresets.size() - 1);
            break;
        case VK_RETURN:
        case VK_SPACE:
            ApplyLimit(index);
            break;
        case VK_ESCAPE:
        case VK_TAB:
            limits_.Close();
            break;
        default:
            break;
        }
        if (key != VK_TAB) {
            return;
        }
    }
    if (key == VK_TAB) {
        focus_ = layout_.Next(focus_, item_, shift);
    } else if (key == VK_ESCAPE) {
        if (!std::exchange(layout_.confirming_cancel, false)) {
            Close();
        }
    } else if (key == VK_RETURN || key == VK_SPACE ||
               (key == VK_DOWN && focus_ == ProgressControl::Limit)) {
        Activate(focus_);
    }
}

void ProgressWindow::DrawSummary(SkCanvas* canvas, float width) const {
    const float right = width - DialogMetrics::kMargin;
    DrawTextBox(canvas, item_.url, fonts_.ui, palette_.text_secondary,
                SkRect::MakeLTRB(12, 8, right, 28));
    const auto row = [&](float top, std::string_view label, std::string_view value) {
        DrawTextBox(canvas, label, fonts_.ui, palette_.text_secondary,
                    SkRect::MakeXYWH(12, top, 112, 20));
        DrawTextBox(canvas, value, fonts_.ui, palette_.text_primary,
                    SkRect::MakeLTRB(128, top, right, top + 20));
    };
    const auto fraction = ProgressFraction(item_);
    const bool transferring = item_.state == TaskState::Downloading;
    const bool pending = item_.state == TaskState::Queued || item_.state == TaskState::Starting;
    row(36, "Status", StateLabel(item_.state));
    auto size = FormatBytes(item_.downloaded_bytes);
    if (fraction) {
        size += " of " + FormatBytes(item_.total_size.value_or(0));
    }
    row(56, "Downloaded", size);
    row(76, "Transfer rate", transferring ? FormatSpeed(item_.speed_bps) : "--");
    row(96, "Time left", transferring && fraction ? FormatEta(item_.eta_seconds.value_or(0)) : "--");
    const std::string_view support = item_.resumable ? "Yes" : "No";
    row(116, "Resume support", pending ? "Checking..." : support);
    row(136, "Connections", std::format("{} of {}", item_.active_connections, item_.max_connections));

    const SkRect bar = SkRect::MakeLTRB(12, 160, right, 182);
    if (layout_.confirming_cancel) {
        DrawTextBox(canvas, "Cancel download? This server may require restarting from the beginning.",
                    fonts_.ui, palette_.text_primary, bar);
    } else if (!item_.error_message.empty()) {
        DrawTextBox(canvas, item_.error_message, fonts_.ui, palette_.text_primary, bar);
    } else if (fraction) {
        DrawProgressBar(canvas, bar, *fraction, StateColor(item_.state, palette_), fonts_.ui,
                        palette_, false);
    } else {
        DrawTextBox(canvas, pending ? "Waiting for file information" : "File size unknown",
                    fonts_.ui, palette_.text_secondary, bar);
    }
}

void ProgressWindow::DrawButton(SkCanvas* canvas, ProgressControl control,
                                std::string_view text) const {
    const auto rect = ToSkRect(ProgressLayout::Bounds(control));
    const bool hovered = rect.contains(mouse_x_, mouse_y_);
    const bool enabled = layout_.Enabled(control, item_);
    if (control == ProgressControl::Limit) {
        DrawDropdownTrigger(canvas, rect, text, fonts_.ui, palette_, hovered, limits_.open, enabled);
    } else {
        const bool pressed = pressed_ == control && hovered && control != ProgressControl::Details;
        DrawToolbarButton(canvas, rect, text, fonts_.ui, palette_, hovered && !pressed, pressed,
                          enabled, control == ProgressControl::Toggle && !layout_.confirming_cancel);
    }
    if (control == ProgressControl::Details) {
        DrawTextBox(canvas, "Details", fonts_.ui, palette_.text_primary,
                    SkRect::MakeXYWH(rect.left() + 12, rect.top(), 48, rect.height()));
        DrawIcon(canvas, layout_.expanded ? IconId::ChevronUp : IconId::ChevronDown,
                 SkRect::MakeXYWH(rect.right() - 24, rect.centerY() - 6, 12, 12),
                 palette_.text_secondary, 1.8F);
    } else if (control == ProgressControl::Decrease || control == ProgressControl::Increase) {
        const SkRect icon_box = SkRect::MakeXYWH(std::round(rect.centerX() - 7.0F),
                                                 std::round(rect.centerY() - 7.0F), 14.0F, 14.0F);
        DrawIcon(canvas, control == ProgressControl::Increase ? IconId::Plus : IconId::Minus,
                 icon_box, enabled ? palette_.text_primary : palette_.text_muted, 1.8F);
    }
}

void ProgressWindow::DrawDetails(SkCanvas* canvas, float width) const {
    using enum ProgressControl;
    const float right = width - DialogMetrics::kMargin;
    auto path = item_.final_path;
    if (path.empty()) {
        path = item_.save_dir / Utf8ToWide(item_.filename).value_or(L"");
    }
    const auto label = [&](float top, std::string_view text) {
        DrawTextBox(canvas, text, fonts_.ui, palette_.text_secondary,
                    SkRect::MakeXYWH(12, top, 112, 20));
    };
    label(240, "Save to");
    DrawTextBox(canvas, WideToUtf8(path.native()).value_or(item_.filename), fonts_.ui,
                palette_.text_primary, SkRect::MakeLTRB(128, 240, right, 260));
    label(264, "File segments");
    const auto map = SkRect::MakeLTRB(128, 264, right, 284);
    if (item_.segments.empty() || !ProgressFraction(item_)) {
        DrawTextBox(canvas, "Not available", fonts_.ui, palette_.text_secondary, map);
    } else {
        DrawSegmentMap(canvas, map, item_.total_size.value_or(0), item_.segments, palette_);
    }
    chart_.Draw(canvas, SkRect::MakeLTRB(12, 292, right, 384), fonts_.ui, palette_);
    label(396, "Max connections");
    DrawButton(canvas, Decrease, {});
    DrawTextBox(canvas, std::to_string(item_.max_connections), fonts_.ui, palette_.text_primary,
                SkRect::MakeXYWH(156, 392, 36, 28), TextAlign::Center);
    DrawButton(canvas, Increase, {});
    DrawTextBox(canvas, "Speed limit", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(284, 392, 72, 28));
    DrawButton(canvas, Limit, item_.speed_limit_bps == 0 ? "Unlimited" : FormatSpeed(item_.speed_limit_bps));
    DrawDropdownPopup(canvas, limits_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

void ProgressWindow::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    using enum ProgressControl;
    DrawSummary(canvas, width);
    DrawClassicDialogFooter(canvas, width, ProgressLayout::kCompact, palette_, {}, nullptr);
    DrawButton(canvas, Details, {});
    DrawButton(canvas, Toggle, layout_.confirming_cancel ? "Yes, cancel" : ProgressToggleLabel(item_.state));
    DrawButton(canvas, Cancel, layout_.confirming_cancel ? "Keep" : "Cancel");
    DrawButton(canvas, Hide, "Hide");
    if (layout_.expanded && height > ProgressLayout::kCompact) {
        DrawDetails(canvas, width);
    }
}

} // namespace rdm
