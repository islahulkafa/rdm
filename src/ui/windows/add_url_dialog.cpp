#include "ui/windows/add_url_dialog.hpp"

#include "base/utf.hpp"
#include "http/url.hpp"
#include "ui/layout/complete_summary.hpp"
#include "ui/widgets/icons.hpp"
#include "ui/widgets/widgets.hpp"

#include "include/core/SkPathBuilder.h"
#include "include/core/SkRRect.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <format>
#include <windows.h>

namespace rdm {
namespace {

constexpr int kDialogWidth = 560;
constexpr int kCollapsedHeight = 226;
constexpr int kExpandedHeight = 358;
constexpr float kFieldH = 26.0F;
constexpr float kFooterH = 44.0F;
constexpr float kBtnH = 28.0F;

constexpr std::string_view kAutomaticCategory{"Auto (by file type)"};
constexpr std::array<const char*, 6> kConnOptions{"Default", "1", "4", "8", "16", "32"};
constexpr std::array<std::uint32_t, 6> kConnValues{0U, 1U, 4U, 8U, 16U, 32U};

[[nodiscard]] TextInputState* ActiveInput(std::span<TextInputState* const> list) noexcept {
    for (auto* p : list) {
        if (p != nullptr && p->focused) {
            return p;
        }
    }
    return nullptr;
}

} // namespace

AddUrlDialog::~AddUrlDialog() noexcept { Close(); }

bool AddUrlDialog::Open(HWND owner, bool dark_title_bar, AddUrlPrefill prefill,
                        SubmitCallback on_submit) {
    on_submit_ = std::move(on_submit);
    popup_click_ = false;
    const auto settings = engine_.Settings();
    captured_url_ = prefill.url;
    user_agent_ = std::move(prefill.user_agent);
    url_input_.SetText(std::move(prefill.url));
    url_input_.Focus(true);
    filename_input_.SetText(std::move(prefill.filename));
    filename_input_.Blur();
    save_dir_input_.SetText(std::move(prefill.save_dir));
    save_dir_input_.Blur();
    checksum_input_.SetText("");
    checksum_input_.Blur();
    user_input_.SetText("");
    user_input_.Blur();
    pass_input_.SetText("");
    pass_input_.Blur();
    referer_ = std::move(prefill.referer);
    cookies_ = std::move(prefill.cookies);

    category_dd_ = DropdownState{};
    category_dd_.id = 1;
    category_options_.assign(1, std::string(kAutomaticCategory));
    for (const auto& category : settings.categories) {
        category_options_.push_back(category.name);
    }
    std::size_t selection = 0;
    if (!prefill.category.empty()) {
        const auto it = std::ranges::find_if(category_options_.begin() + 1, category_options_.end(),
                                             [&](std::string_view option) {
            return CategoryNamesEqual(option, prefill.category);
        });
        selection = static_cast<std::size_t>(it - category_options_.begin());
        if (it == category_options_.end()) {
            category_options_.push_back(std::move(prefill.category));
        }
    }
    SelectCategory(selection, settings);

    conns_dd_ = DropdownState{};
    conns_dd_.id = 2;
    conns_dd_.options.assign(kConnOptions.begin(), kConnOptions.end());

    probe_size_text_.clear();
    probe_resume_text_.clear();
    probe_error_text_.clear();
    probe_resumable_ = false;
    error_text_.clear();
    probing_ = false;
    advanced_open_ = false;
    cursor_visible_ = true;

    host_.SetClearColor(palette_.bg_surface);

    auto get_clip = [this]() { return Win32Window::GetClipboardText(host_.Window().Hwnd()); };
    auto set_clip = [this](std::string_view sv) {
        Win32Window::SetClipboardText(host_.Window().Hwnd(), sv);
    };

    Win32Callbacks cb;
    cb.on_wake = [this]() { PollProbeResult(); };
    cb.on_cursor_tick = [this]() {
        cursor_visible_ = !cursor_visible_;
        host_.RequestRedraw();
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (category_dd_.open || conns_dd_.open) {
            host_.Window().SetCursorShape(CursorShape::Arrow);
            host_.RequestRedraw();
            return;
        }
        const std::array<std::pair<TextInputState*, SkRect>, 6> fields{{
            {&url_input_, url_rect_},
            {&filename_input_, filename_rect_},
            {&save_dir_input_, save_dir_rect_},
            {&checksum_input_, checksum_rect_},
            {&user_input_, user_rect_},
            {&pass_input_, pass_rect_},
        }};
        bool over_input = false;
        for (std::size_t i = 0; i < fields.size(); ++i) {
            if (i >= 3U && !advanced_open_) {
                break;
            }
            const auto& [inp, r] = fields[i];
            if (inp->mouse_selecting) {
                (void)HandleTextInputMouseMove(*inp, r, fonts_.ui, x, false, true);
            }
            if (r.contains(x, y)) {
                over_input = true;
            }
        }
        host_.Window().SetCursorShape(over_input ? CursorShape::IBeam : CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_leave = [this]() {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_wheel = [this](float delta, float x, float y, bool) {
        if (!category_dd_.open || !category_dd_.popup_rect.Contains(x, y) || delta == 0.0F) {
            return;
        }
        if (delta < 0.0F) {
            ++category_offset_;
        } else if (category_offset_ > 0) {
            --category_offset_;
        }
        LayoutCategoryPopup();
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this]() {
        popup_click_ = false;
        url_input_.mouse_selecting = false;
        filename_input_.mouse_selecting = false;
        save_dir_input_.mouse_selecting = false;
        checksum_input_.mouse_selecting = false;
        user_input_.mouse_selecting = false;
        pass_input_.mouse_selecting = false;
        host_.RequestRedraw();
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        if (down) {
            popup_click_ = category_dd_.open || conns_dd_.open;
            if (popup_click_) {
                if (const auto hit = category_dd_.HitTestItem(x, y)) {
                    SelectCategory(category_offset_ + *hit, engine_.Settings());
                } else if (const auto connection = conns_dd_.HitTestItem(x, y)) {
                    conns_dd_.selected_index = *connection;
                }
                category_dd_.Close();
                conns_dd_.Close();
                host_.RequestRedraw();
                return;
            }

            const std::array<std::pair<TextInputState*, SkRect>, 6> fields{{
                {&url_input_, url_rect_},
                {&filename_input_, filename_rect_},
                {&save_dir_input_, save_dir_rect_},
                {&checksum_input_, checksum_rect_},
                {&user_input_, user_rect_},
                {&pass_input_, pass_rect_},
            }};
            bool hit_input = false;
            for (std::size_t i = 0; i < fields.size(); ++i) {
                auto& [inp, r] = fields[i];
                if ((i >= 3U && !advanced_open_) || !r.contains(x, y)) {
                    inp->Blur();
                } else {
                    hit_input = HandleTextInputMouseDown(*inp, r,
                                                         (i == 3U) ? fonts_.mono : fonts_.ui, x, y,
                                                         false, true, shift);
                }
            }
            if (hit_input) {
                cursor_visible_ = true;
                host_.Window().ResetCursorTimer(530);
                host_.RequestRedraw();
                return;
            }

            if (cat_dd_rect_.contains(x, y)) {
                popup_click_ = true;
                category_offset_ = selected_category_;
                LayoutCategoryPopup();
                host_.Window().SetCursorShape(CursorShape::Arrow);
                host_.RequestRedraw();
                return;
            }
            if (advanced_open_ && conn_dd_rect_.contains(x, y)) {
                popup_click_ = true;
                LayoutDropdownPopup(conns_dd_, FromSkRect(conn_dd_rect_),
                                    host_.LogicalWidth(), host_.LogicalHeight(), 22.0F);
                host_.Window().SetCursorShape(CursorShape::Arrow);
                host_.RequestRedraw();
                return;
            }
            host_.RequestRedraw();
            return;
        }

        url_input_.mouse_selecting = false;
        filename_input_.mouse_selecting = false;
        save_dir_input_.mouse_selecting = false;
        checksum_input_.mouse_selecting = false;
        user_input_.mouse_selecting = false;
        pass_input_.mouse_selecting = false;

        // Closing or choosing a popup row on mouse-down must also consume its release.
        if (std::exchange(popup_click_, false) || category_dd_.open || conns_dd_.open) {
            return;
        }
        if (probe_btn_.contains(x, y)) {
            if (!probing_) {
                TriggerProbe();
            }
        } else if (browse_btn_.contains(x, y)) {
            if (auto chosen = Win32Window::BrowseFolderDialog(host_.Window().Hwnd())) {
                save_dir_input_.SetText(WideToUtf8(chosen->wstring()).value_or(""));
                host_.RequestRedraw();
            }
        } else if (adv_btn_.contains(x, y)) {
            ToggleAdvanced();
        } else if (download_btn_.contains(x, y)) {
            Submit(true);
        } else if (queue_btn_.contains(x, y)) {
            Submit(false);
        } else if (cancel_btn_.contains(x, y)) {
            Close();
        }
    };
    cb.on_key = [this, get_clip, set_clip](std::uint32_t vk, bool down, bool ctrl, bool shift,
                                           bool) {
        if (!down) {
            return;
        }
        if (vk == VK_ESCAPE) {
            if (category_dd_.open || conns_dd_.open) {
                category_dd_.Close();
                conns_dd_.Close();
                host_.RequestRedraw();
            } else {
                Close();
            }
            return;
        }
        if (vk == VK_TAB) {
            if (advanced_open_) {
                const std::array<TextInputState*, 6> order{&url_input_,    &filename_input_,
                                                           &save_dir_input_, &checksum_input_,
                                                           &user_input_,     &pass_input_};
                (void)CycleTextInputFocus(order, shift);
            } else {
                const std::array<TextInputState*, 3> order{&url_input_, &filename_input_,
                                                           &save_dir_input_};
                (void)CycleTextInputFocus(order, shift);
            }
            cursor_visible_ = true;
            host_.RequestRedraw();
            return;
        }
        if (vk == VK_RETURN) {
            Submit(true);
            return;
        }
        const std::array<TextInputState*, 6> order{&url_input_,    &filename_input_,
                                                   &save_dir_input_, &checksum_input_,
                                                   &user_input_,     &pass_input_};
        const TextInputKeyCallbacks clipboard{.get_clipboard = get_clip, .set_clipboard = set_clip};
        if (auto* inp = ActiveInput(order);
            inp != nullptr && HandleTextInputKey(*inp, vk, ctrl, shift, clipboard)) {
            cursor_visible_ = true;
            host_.Window().ResetCursorTimer(530);
            host_.RequestRedraw();
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        if (cp < 0x20U || cp == 0x7FU) {
            return;
        }
        const std::array<TextInputState*, 6> order{&url_input_,    &filename_input_,
                                                   &save_dir_input_, &checksum_input_,
                                                   &user_input_,     &pass_input_};
        if (auto* inp = ActiveInput(order)) {
            inp->InsertChar(cp);
            cursor_visible_ = true;
            host_.Window().ResetCursorTimer(530);
            host_.RequestRedraw();
        }
    };

    HostRenderCallbacks rcb;
    rcb.on_render = [this](SkCanvas* canvas, float w, float h) { RenderOffscreen(canvas, w, h); };

    Win32WindowOptions opts;
    opts.is_main_window = false;
    opts.resizable = false;
    opts.minimize_box = false;
    opts.maximize_box = false;
    opts.dark_title_bar = dark_title_bar;
    opts.owner = owner;

    const bool ok = host_.Create(L"Download File Info", kDialogWidth, kCollapsedHeight,
                                 std::move(cb), std::move(rcb), opts);
    if (ok) {
        host_.Window().ShowAndRestore();
        host_.Window().ResetCursorTimer(530);
        if (!url_input_.text.empty()) {
            TriggerProbe();
        }
    }
    return ok;
}

void AddUrlDialog::SelectCategory(std::size_t index, const AppSettings& settings) {
    selected_category_ = index;
    save_dir_input_.placeholder = index == 0
        ? "Choose automatically by file type"
        : WideToUtf8(settings.SaveDirForCategory(category_options_.at(index)).native()).value_or("");
}

void AddUrlDialog::LayoutCategoryPopup() {
    constexpr float item_height = 22.0F;
    const auto visible = std::min(category_options_.size(), static_cast<std::size_t>(
        std::max(1.0F, (host_.LogicalHeight() - 12.0F) / item_height)));
    category_offset_ = std::min(category_offset_, category_options_.size() - visible);
    const auto begin = category_options_.begin() + static_cast<std::ptrdiff_t>(category_offset_);
    category_dd_.options.assign(begin, begin + static_cast<std::ptrdiff_t>(visible));
    category_dd_.selected_index = selected_category_ < category_offset_
        ? visible : selected_category_ - category_offset_;
    LayoutDropdownPopup(category_dd_, FromSkRect(cat_dd_rect_), host_.LogicalWidth(),
                        host_.LogicalHeight(), item_height);
}

void AddUrlDialog::Close() noexcept {
    if (probe_state_) {
        {
            std::scoped_lock lk(probe_state_->mutex);
            probe_state_->alive = false;
        }
        probe_state_.reset();
    }
    captured_url_.clear();
    referer_.clear();
    cookies_.clear();
    user_agent_.clear();
    host_.Destroy();
}

void AddUrlDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void AddUrlDialog::ToggleAdvanced() noexcept {
    advanced_open_ = !advanced_open_;
    category_dd_.Close();
    conns_dd_.Close();
    if (!advanced_open_) {
        checksum_input_.Blur();
        user_input_.Blur();
        pass_input_.Blur();
    }
    host_.Window().ResizeClient(kDialogWidth, advanced_open_ ? kExpandedHeight : kCollapsedHeight);
    host_.RequestRedraw();
}

void AddUrlDialog::DropMismatchedCapture() {
    if (url_input_.text != captured_url_) {
        referer_.clear();
        cookies_.clear();
        user_agent_.clear();
    }
}

void AddUrlDialog::TriggerProbe() {
    if (url_input_.text.empty()) {
        error_text_ = "Enter an HTTP or HTTPS URL first.";
        host_.RequestRedraw();
        return;
    }
    error_text_.clear();
    probe_error_text_.clear();
    probing_ = true;
    probe_size_text_ = "Checking...";
    probe_resume_text_.clear();
    probe_resumable_ = false;
    host_.RequestRedraw();

    if (probe_state_) {
        std::scoped_lock lk(probe_state_->mutex);
        probe_state_->alive = false;
    }
    auto st = std::make_shared<SharedProbeState>();
    probe_state_ = st;

    const auto settings = engine_.Settings();
    TlsConfig tls;
    tls.check_revocation = settings.check_revocation;

    HWND hwnd = host_.Window().Hwnd();
    DropMismatchedCapture();
    auto on_probe = [st, hwnd](Result<ProbeResult> res) {
        std::scoped_lock lk(st->mutex);
        if (!st->alive) {
            return;
        }
        st->result = std::move(res);
        st->done = true;
        if (hwnd != nullptr) {
            PostMessageW(hwnd, WM_APP + 1, 0, 0);
        }
    };
    engine_.ProbeUrl(url_input_.text, tls, std::move(on_probe), referer_, cookies_, user_agent_);
}

void AddUrlDialog::PollProbeResult() {
    if (!probe_state_) {
        return;
    }
    std::optional<Result<ProbeResult>> res;
    {
        std::scoped_lock lk(probe_state_->mutex);
        if (!probe_state_->done) {
            return;
        }
        res = std::move(probe_state_->result);
        probe_state_->done = false;
    }
    probing_ = false;
    if (!res) {
        return;
    }
    if (!*res) {
        probe_size_text_ = "Unavailable";
        probe_resume_text_.clear();
        probe_resumable_ = false;
        probe_error_text_ = "Probe failed: " + res->error().message;
    } else {
        const auto& pr = **res;
        probe_size_text_ = pr.total_size ? FormatBytes(*pr.total_size) : "Unknown size";
        probe_resumable_ = pr.resumable;
        probe_resume_text_ = pr.resumable ? "Resumable" : "Single stream";
        probe_error_text_.clear();
        if (filename_input_.text.empty() && !pr.suggested_filename.empty()) {
            filename_input_.SetText(pr.suggested_filename);
        }
    }
    host_.RequestRedraw();
}

void AddUrlDialog::Submit(bool start_immediately) {
    if (url_input_.text.empty()) {
        error_text_ = "URL is required.";
        url_input_.Focus(false);
        host_.RequestRedraw();
        return;
    }
    auto parsed = Url::Parse(url_input_.text);
    if (!parsed || (parsed->scheme != "http" && parsed->scheme != "https")) {
        error_text_ = "Enter a valid http:// or https:// URL.";
        url_input_.Focus(false);
        host_.RequestRedraw();
        return;
    }

    AddDownloadRequest req;
    req.url = url_input_.text;
    req.filename = filename_input_.text;
    if (!save_dir_input_.text.empty()) {
        if (auto w = Utf8ToWide(save_dir_input_.text)) {
            req.save_dir = std::filesystem::path(*w);
        }
    }
    if (selected_category_ > 0 && selected_category_ < category_options_.size()) {
        req.category = category_options_.at(selected_category_);
    }
    if (conns_dd_.selected_index < kConnValues.size()) {
        req.max_connections = kConnValues[conns_dd_.selected_index];
    }
    req.checksum = checksum_input_.text;
    DropMismatchedCapture();
    req.user_agent = user_agent_;
    req.referer = referer_;
    req.cookies = cookies_;
    req.username = user_input_.text;
    req.password = pass_input_.text;
    req.start_immediately = start_immediately;

    auto cb = std::move(on_submit_);
    Close();
    if (cb) {
        cb(std::move(req));
    }
}

void AddUrlDialog::Layout(float width, float height) noexcept {
    constexpr float kPad = 16.0F;
    constexpr float kPreviewW = 120.0F;
    constexpr float kColGap = 14.0F;
    constexpr float kLabelW = 70.0F;

    const float preview_x = width - kPad - kPreviewW;
    const float left_right = preview_x - kColGap;
    const float field_x = kPad + kLabelW;
    const float field_w = std::max(120.0F, left_right - field_x);
    float y = 16.0F;

    url_rect_ = SkRect::MakeXYWH(field_x, y, field_w - 34.0F, kFieldH);
    probe_btn_ = SkRect::MakeXYWH(url_rect_.right() + 4.0F, y, 30.0F, kFieldH);
    y += 34.0F;

    cat_dd_rect_ = SkRect::MakeXYWH(field_x, y, std::min(176.0F, field_w), kFieldH);
    y += 34.0F;

    filename_rect_ = SkRect::MakeXYWH(field_x, y, field_w, kFieldH);
    y += 34.0F;

    save_dir_rect_ = SkRect::MakeXYWH(field_x, y, field_w - 34.0F, kFieldH);
    browse_btn_ = SkRect::MakeXYWH(save_dir_rect_.right() + 4.0F, y, 30.0F, kFieldH);

    preview_rect_ = SkRect::MakeLTRB(preview_x, 16.0F, width - kPad, save_dir_rect_.bottom());

    if (advanced_open_) {
        const float grp_top = save_dir_rect_.bottom() + 18.0F;
        adv_group_rect_ = SkRect::MakeLTRB(kPad, grp_top, width - kPad, grp_top + 130.0F);
        const float adv_field_x = adv_group_rect_.left() + 92.0F;
        const float adv_field_w = std::max(120.0F, adv_group_rect_.right() - 12.0F - adv_field_x);
        float ay = grp_top + 20.0F;

        conn_dd_rect_ = SkRect::MakeXYWH(adv_field_x, ay, 118.0F, kFieldH);
        ay += 34.0F;

        checksum_rect_ = SkRect::MakeXYWH(adv_field_x, ay, adv_field_w, kFieldH);
        ay += 34.0F;

        const float auth_w = (adv_field_w - 8.0F) * 0.5F;
        user_rect_ = SkRect::MakeXYWH(adv_field_x, ay, auth_w, kFieldH);
        pass_rect_ = SkRect::MakeXYWH(user_rect_.right() + 8.0F, ay, auth_w, kFieldH);
    } else {
        adv_group_rect_ = SkRect::MakeEmpty();
        conn_dd_rect_ = SkRect::MakeEmpty();
        checksum_rect_ = SkRect::MakeEmpty();
        user_rect_ = SkRect::MakeEmpty();
        pass_rect_ = SkRect::MakeEmpty();
    }

    const float footer_top = height - kFooterH;
    const float btn_y = footer_top + (kFooterH - kBtnH) * 0.5F;

    adv_btn_ = SkRect::MakeXYWH(kPad, btn_y, 104.0F, kBtnH);
    cancel_btn_ = SkRect::MakeXYWH(width - kPad - 74.0F, btn_y, 74.0F, kBtnH);
    download_btn_ = SkRect::MakeXYWH(cancel_btn_.left() - 8.0F - 116.0F, btn_y, 116.0F, kBtnH);
    queue_btn_ = SkRect::MakeXYWH(download_btn_.left() - 8.0F - 114.0F, btn_y, 114.0F, kBtnH);
}

void AddUrlDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    Layout(width, height);

    auto draw_label = [&](SkRect row, float left_x, std::string_view label) {
        DrawTextBox(canvas, label, fonts_.ui, palette_.text_primary,
                    SkRect::MakeLTRB(left_x, row.top(), row.left() - 6.0F, row.bottom()),
                    TextAlign::Left, true);
    };

    // Main left-column fields
    draw_label(url_rect_, 16.0F, "URL");
    DrawSearchInput(canvas, url_rect_, url_input_, fonts_.ui, palette_, cursor_visible_, false);
    {
        const bool hov = probe_btn_.contains(mouse_x_, mouse_y_);
        DrawToolbarButton(canvas, probe_btn_, "", fonts_.ui, palette_, hov, false, !probing_,
                          false);
        const SkRect rbox = SkRect::MakeXYWH(std::round(probe_btn_.centerX() - 8.0F),
                                             std::round(probe_btn_.centerY() - 8.0F), 16.0F, 16.0F);
        DrawIcon(canvas, IconId::Refresh, rbox,
                 probing_ ? palette_.text_muted : palette_.text_primary, 2.0F);
    }

    draw_label(cat_dd_rect_, 16.0F, "Category");
    DrawDropdownTrigger(canvas, cat_dd_rect_,
                        selected_category_ < category_options_.size()
                            ? category_options_.at(selected_category_)
                            : "Auto",
                        fonts_.ui, palette_, cat_dd_rect_.contains(mouse_x_, mouse_y_),
                        category_dd_.open);

    draw_label(filename_rect_, 16.0F, "File name");
    DrawSearchInput(canvas, filename_rect_, filename_input_, fonts_.ui, palette_, cursor_visible_,
                    false);

    draw_label(save_dir_rect_, 16.0F, "Save to");
    DrawSearchInput(canvas, save_dir_rect_, save_dir_input_, fonts_.ui, palette_, cursor_visible_,
                    false);
    DrawToolbarButton(canvas, browse_btn_, "...", fonts_.ui, palette_,
                      browse_btn_.contains(mouse_x_, mouse_y_), false, true, false);

    // Inline error / probe failure message
    const std::string& inline_err = !error_text_.empty() ? error_text_ : probe_error_text_;
    if (!inline_err.empty()) {
        (void)DrawWrappedTextBox(canvas, inline_err, fonts_.caption, palette_.status_error,
                                 SkRect::MakeLTRB(16.0F, save_dir_rect_.bottom() + 4.0F,
                                                  width - 16.0F, save_dir_rect_.bottom() + 34.0F),
                                 TextAlign::Left, VerticalAlign::Top);
    }

    // Right-column IDM File Preview Sidebar
    {
        SkPaint bg;
        bg.setColor(ToSkColor(palette_.bg_canvas));
        canvas->drawRect(preview_rect_, bg);

        SkPaint br;
        br.setStyle(SkPaint::kStroke_Style);
        br.setColor(ToSkColor(palette_.border_subtle));
        SkRect b = preview_rect_;
        b.inset(0.5F, 0.5F);
        canvas->drawRect(b, br);

        const FileBadgeVisual vis =
            ResolveFileBadge(filename_input_.text, url_input_.text, palette_);
        DrawFileBadge(canvas, preview_rect_.centerX(), preview_rect_.top() + 12.0F, vis,
                      fonts_.ui, palette_);

        const float text_top = preview_rect_.top() + 64.0F;
        const std::string size_label =
            probe_size_text_.empty() ? "Ready" : probe_size_text_;
        const float size_h = DrawWrappedTextBox(
            canvas, size_label, fonts_.ui, palette_.text_primary,
            SkRect::MakeLTRB(preview_rect_.left() + 6.0F, text_top,
                             preview_rect_.right() - 6.0F, text_top + 32.0F),
            TextAlign::Center, VerticalAlign::Top);

        const std::string sub_label =
            !probe_resume_text_.empty() ? probe_resume_text_ : vis.type_label;
        const ColorRgba sub_color =
            probe_resumable_ ? palette_.status_downloading : palette_.text_muted;
        const float sub_top = text_top + std::max(18.0F, size_h + 2.0F);
        (void)DrawWrappedTextBox(canvas, sub_label, fonts_.ui, sub_color,
                                 SkRect::MakeLTRB(preview_rect_.left() + 6.0F, sub_top,
                                                  preview_rect_.right() - 6.0F,
                                                  preview_rect_.bottom() - 4.0F),
                                 TextAlign::Center, VerticalAlign::Top);
    }

    // Collapsible Advanced Drawer
    if (advanced_open_) {
        DrawGroupBox(canvas, adv_group_rect_, "Advanced", fonts_.caption, palette_);

        const float adv_lx = adv_group_rect_.left() + 12.0F;
        draw_label(conn_dd_rect_, adv_lx, "Connections");
        DrawDropdownTrigger(canvas, conn_dd_rect_,
                            conns_dd_.selected_index < conns_dd_.options.size()
                                ? conns_dd_.options[conns_dd_.selected_index]
                                : "Default",
                            fonts_.ui, palette_, conn_dd_rect_.contains(mouse_x_, mouse_y_),
                            conns_dd_.open);

        draw_label(checksum_rect_, adv_lx, "Checksum");
        DrawSearchInput(canvas, checksum_rect_, checksum_input_, fonts_.mono, palette_,
                        cursor_visible_, false);

        draw_label(user_rect_, adv_lx, "Auth");
        DrawSearchInput(canvas, user_rect_, user_input_, fonts_.ui, palette_, cursor_visible_,
                        false);
        DrawSearchInput(canvas, pass_rect_, pass_input_, fonts_.ui, palette_, cursor_visible_,
                        false);
    }

    // Footer bar
    {
        const float footer_top = height - kFooterH;
        SkPaint sep;
        sep.setColor(ToSkColor(palette_.border_subtle));
        canvas->drawLine(0.0F, footer_top + 0.5F, width, footer_top + 0.5F, sep);
    }

    {
        const bool hov = adv_btn_.contains(mouse_x_, mouse_y_);
        DrawToolbarButton(canvas, adv_btn_, "", fonts_.ui, palette_, hov, false, true, false);
        const SkRect lbl_box = SkRect::MakeLTRB(adv_btn_.left() + 10.0F, adv_btn_.top(),
                                                adv_btn_.right() - 22.0F, adv_btn_.bottom());
        DrawTextBox(canvas, "Advanced", fonts_.ui, palette_.text_primary, lbl_box, TextAlign::Left,
                    false);
        const SkRect chev_box = SkRect::MakeXYWH(std::round(adv_btn_.right() - 20.0F),
                                                 std::round(adv_btn_.centerY() - 6.0F), 12.0F,
                                                 12.0F);
        DrawIcon(canvas, advanced_open_ ? IconId::ChevronUp : IconId::ChevronDown, chev_box,
                 palette_.text_secondary, 1.8F);
    }
    DrawToolbarButton(canvas, queue_btn_, "Download Later", fonts_.ui, palette_,
                      queue_btn_.contains(mouse_x_, mouse_y_), false, true, false);
    DrawToolbarButton(canvas, download_btn_, "Start Download", fonts_.ui, palette_,
                      download_btn_.contains(mouse_x_, mouse_y_), false, true, true);
    DrawToolbarButton(canvas, cancel_btn_, "Cancel", fonts_.ui, palette_,
                      cancel_btn_.contains(mouse_x_, mouse_y_), false, true, false);

    DrawDropdownPopup(canvas, category_dd_, mouse_x_, mouse_y_, fonts_.ui, palette_);
    if (advanced_open_) {
        DrawDropdownPopup(canvas, conns_dd_, mouse_x_, mouse_y_, fonts_.ui, palette_);
    }
}

} // namespace rdm
