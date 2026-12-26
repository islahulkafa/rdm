#include "ui/windows/batch_dialog.hpp"

#include "base/utf.hpp"
#include "ui/widgets/widgets.hpp"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <format>
#include <fstream>
#include <sstream>

namespace rdm {
namespace {

constexpr float kRowH = 22.0F;

struct BatchDef {
    BatchField id;
    SkRect rect;
    const char* label;
    constexpr BatchDef(BatchField f, SkRect r, const char* l) noexcept : id(f), rect(r), label(l) {}
};

constexpr std::array<BatchDef, 13> kBatchDefs{{
    {BatchField::Pattern, SkRect::MakeXYWH(108, 16, 312, 26), "URL / Pattern"},
    {BatchField::Expand, SkRect::MakeXYWH(428, 16, 64, 26), "Expand"},
    {BatchField::Paste, SkRect::MakeXYWH(500, 16, 64, 26), "Paste"},
    {BatchField::ImportFile, SkRect::MakeXYWH(16, 50, 80, 26), "Import..."},
    {BatchField::SelectAll, SkRect::MakeXYWH(104, 50, 78, 26), "Select All"},
    {BatchField::ClearAll, SkRect::MakeXYWH(190, 50, 58, 26), "None"},
    {BatchField::List, SkRect::MakeXYWH(16, 84, 548, 244), ""},
    {BatchField::Category, SkRect::MakeXYWH(16, 340, 136, 26), ""},
    {BatchField::SaveDir, SkRect::MakeXYWH(216, 340, 304, 26), "Save to"},
    {BatchField::Browse, SkRect::MakeXYWH(528, 340, 36, 26), "..."},
    {BatchField::Later, SkRect::MakeXYWH(280, 404, 108, 28), "Download Later"},
    {BatchField::StartAll, SkRect::MakeXYWH(396, 404, 84, 28), "Start All"},
    {BatchField::Cancel, SkRect::MakeXYWH(488, 404, 76, 28), "Cancel"},
},};

[[nodiscard]] const BatchDef& BatchInfo(BatchField field) noexcept {
    for (const auto& def : kBatchDefs) {
        if (def.id == field) {
            return def;
        }
    }
    return kBatchDefs.front();
}

[[nodiscard]] UiRect TrackRect() noexcept {
    const SkRect list = BatchInfo(BatchField::List).rect;
    return UiRect{
        .x = list.right() - 10.0F,
        .y = list.top() + 2.0F,
        .w = 8.0F,
        .h = list.height() - 4.0F,
    };
}

[[nodiscard]] std::optional<std::string> ReadFileUtf8(const std::filesystem::path& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        return std::nullopt;
    }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

} // namespace

bool BatchDialog::Open(HWND owner, bool dark_title_bar, std::string initial_text,
                       SubmittedCallback on_submitted) {
    on_submitted_ = std::move(on_submitted);
    form_ = BatchForm(engine_.Settings());
    dropdown_ = {};
    scroll_ = {};
    pressed_ = BatchField::None;
    error_text_.clear();
    if (!initial_text.empty()) {
        form_.LoadText(initial_text);
        if (form_.items.empty()) {
            form_.pattern_input.SetText(std::move(initial_text));
        }
    }
    SyncScroll();
    Focus(BatchField::Pattern, false);

    if (IsOpen()) {
        host_.SetClearColor(palette_.bg_surface);
        host_.Window().SetDarkTitleBar(dark_title_bar);
        host_.Window().ShowAndRestore();
        host_.RequestRedraw();
        return true;
    }

    host_.SetClearColor(palette_.bg_surface);
    Win32Callbacks cb;
    cb.on_cursor_tick = [this] {
        if (Input(focus_) != nullptr) {
            cursor_visible_ = !cursor_visible_;
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_move = [this](float x, float y) {
        mouse_x_ = x;
        mouse_y_ = y;
        if (scroll_.scrollbar_dragging) {
            scroll_.UpdateScrollbarDrag(TrackRect(), y);
        } else if (auto* input = Input(focus_); input != nullptr && input->mouse_selecting) {
            (void)HandleTextInputMouseMove(*input, FieldRect(focus_), fonts_.ui, x, false, true);
        }
        bool over_input = false;
        if (!dropdown_.open) {
            over_input = FieldRect(BatchField::Pattern).contains(x, y) ||
                         FieldRect(BatchField::SaveDir).contains(x, y);
        }
        host_.Window().SetCursorShape(over_input ? CursorShape::IBeam : CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_mouse_leave = [this] {
        mouse_x_ = -1.0F;
        mouse_y_ = -1.0F;
        host_.Window().SetCursorShape(CursorShape::Arrow);
        host_.RequestRedraw();
    };
    cb.on_capture_lost = [this] {
        pressed_ = BatchField::None;
        scroll_.EndScrollbarDrag();
        if (auto* input = Input(focus_); input != nullptr) {
            input->mouse_selecting = false;
        }
        host_.RequestRedraw();
    };
    cb.on_mouse_wheel = [this](float delta, float x, float y, bool) {
        if (FieldRect(BatchField::List).contains(x, y)) {
            scroll_.ScrollBy(-delta * kRowH * 3.0F);
            host_.RequestRedraw();
        }
    };
    cb.on_mouse_button = [this](MouseButton btn, bool down, float x, float y, bool, bool shift) {
        if (btn != MouseButton::Left) {
            return;
        }
        mouse_x_ = x;
        mouse_y_ = y;
        if (down) {
            MouseDown(x, y, shift);
        } else {
            MouseUp(x, y);
        }
        host_.RequestRedraw();
    };
    cb.on_key = [this](std::uint32_t vk, bool down, bool ctrl, bool shift, bool) {
        if (down) {
            Key(vk, ctrl, shift);
            host_.RequestRedraw();
        }
    };
    cb.on_char = [this](std::uint32_t cp) {
        auto* input = Input(focus_);
        if (input == nullptr || cp < 0x20U || cp == 0x7FU) {
            return;
        }
        input->InsertChar(cp);
        form_.custom_dir = form_.custom_dir || (focus_ == BatchField::SaveDir);
        cursor_visible_ = true;
        error_text_.clear();
        host_.RequestRedraw();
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

    const bool ok = host_.Create(L"Batch Download", 580, 440, std::move(cb), std::move(rcb), opts);
    if (!ok) {
        return false;
    }
    host_.Window().ResetCursorTimer(530);
    if (owner == nullptr) {
        host_.Window().ShowAndRestore();
    }
    return true;
}

bool BatchDialog::LoadFromFile(const std::filesystem::path& path) {
    const auto content = ReadFileUtf8(path);
    if (!content.has_value()) {
        error_text_ = "Could not read selected file.";
        return false;
    }
    form_.LoadText(*content);
    SyncScroll();
    error_text_ = form_.items.empty() ? "No valid HTTP/HTTPS URLs found." : "";
    host_.RequestRedraw();
    return !form_.items.empty();
}

void BatchDialog::Close() noexcept { host_.Destroy(); }

void BatchDialog::UpdatePalette(const ThemePalette& palette, bool dark_title_bar) noexcept {
    palette_ = palette;
    host_.SetClearColor(palette_.bg_surface);
    host_.Window().SetDarkTitleBar(dark_title_bar);
    host_.RequestRedraw();
}

void BatchDialog::SyncScroll() {
    scroll_.SetBounds(static_cast<float>(form_.items.size()) * kRowH,
                      FieldRect(BatchField::List).height() - 2.0F);
}

SkRect BatchDialog::FieldRect(BatchField field) noexcept {
    return BatchInfo(field).rect;
}

TextInputState* BatchDialog::Input(BatchField field) noexcept {
    switch (field) {
    case BatchField::Pattern: return &form_.pattern_input;
    case BatchField::SaveDir: return &form_.save_dir_input;
    default: return nullptr;
    }
}

bool BatchDialog::Enabled(BatchField field) const noexcept {
    switch (field) {
    case BatchField::Expand: return !form_.pattern_input.text.empty();
    case BatchField::SelectAll:
    case BatchField::ClearAll: return !form_.items.empty();
    case BatchField::Later:
    case BatchField::StartAll: return form_.SelectedCount() > 0U;
    default: return field != BatchField::None;
    }
}

void BatchDialog::Focus(BatchField field, bool select_all) {
    if (auto* old = Input(focus_); old != nullptr && field != focus_) {
        old->Blur();
    }
    focus_ = field;
    if (auto* input = Input(field); input != nullptr) {
        input->Focus(select_all);
        cursor_visible_ = true;
    }
}

void BatchDialog::Activate(BatchField field) {
    error_text_.clear();
    switch (field) {
    case BatchField::Expand:
        form_.ExpandPattern();
        SyncScroll();
        if (form_.items.empty()) {
            error_text_ = "Enter a valid URL or [start-end] pattern.";
        }
        break;
    case BatchField::Paste: {
        const std::string clip = Win32Window::GetClipboardText(host_.Window().Hwnd());
        form_.LoadText(clip);
        SyncScroll();
        if (form_.items.empty()) {
            error_text_ = "Clipboard has no valid HTTP/HTTPS URLs.";
        }
        break;
    }
    case BatchField::ImportFile:
        if (const auto path = Win32Window::BrowseFileDialog(
                host_.Window().Hwnd(), L"Import URL List", L"URL Lists (*.txt;*.ef2)",
                L"*.txt;*.ef2")) {
            (void)LoadFromFile(*path);
        }
        break;
    case BatchField::SelectAll: form_.SelectAll(); break;
    case BatchField::ClearAll: form_.ClearSelection(); break;
    case BatchField::Category:
        if (dropdown_.open) {
            form_.SelectCategory(dropdown_.selected_index);
            dropdown_.Close();
        } else {
            dropdown_.options = form_.category_options;
            dropdown_.selected_index = form_.category_index;
            LayoutDropdownPopup(dropdown_, FromSkRect(FieldRect(BatchField::Category)), 580.0F,
                                440.0F);
        }
        break;
    case BatchField::Browse:
        if (const auto path = Win32Window::BrowseFolderDialog(host_.Window().Hwnd())) {
            form_.SetCustomSaveDir(*path);
        }
        break;
    case BatchField::Later: Submit(false); break;
    case BatchField::StartAll: Submit(true); break;
    case BatchField::Cancel: Close(); break;
    default: break;
    }
}

void BatchDialog::Submit(bool start_immediately) {
    auto requests = form_.BuildRequests(start_immediately);
    if (requests.empty()) {
        error_text_ = "Select at least one URL.";
        return;
    }
    std::size_t added = 0;
    for (auto& req : requests) {
        if (engine_.AddDownload(std::move(req)).has_value()) {
            ++added;
        }
    }
    if (added == 0U) {
        error_text_ = "Could not add selected URLs.";
        return;
    }
    auto cb = std::move(on_submitted_);
    Close();
    if (cb) {
        cb(added);
    }
}

void BatchDialog::MouseDown(float x, float y, bool shift) {
    keyboard_focus_ = false;
    pressed_ = BatchField::None;
    if (dropdown_.open) {
        if (const auto index = dropdown_.HitTestItem(x, y)) {
            form_.SelectCategory(*index);
            dropdown_.Close();
            return;
        }
        dropdown_.Close();
        if (FieldRect(BatchField::Category).contains(x, y)) {
            return;
        }
    }
    const SkRect list_rect = FieldRect(BatchField::List);
    if (list_rect.contains(x, y)) {
        Focus(BatchField::List);
        if (scroll_.MaxScroll() > 0.0F && x >= list_rect.right() - 12.0F) {
            scroll_.BeginScrollbarDrag(TrackRect(), x, y);
            return;
        }
        const float rel_y = y - (list_rect.top() + 1.0F) + scroll_.offset_y;
        const auto idx = static_cast<std::size_t>(std::max(0.0F, rel_y) / kRowH);
        if (rel_y >= 0.0F && idx < form_.items.size()) {
            form_.Toggle(idx);
        }
        return;
    }
    for (const auto& def : kBatchDefs) {
        if (def.id != BatchField::List && def.rect.contains(x, y)) {
            if (!Enabled(def.id)) {
                return;
            }
            Focus(def.id, false);
            if (auto* input = Input(def.id); input != nullptr) {
                (void)HandleTextInputMouseDown(*input, def.rect, fonts_.ui, x, y, false, true,
                                               shift);
            } else if (def.id == BatchField::Category) {
                Activate(def.id);
            } else {
                pressed_ = def.id;
            }
            return;
        }
    }
}

void BatchDialog::MouseUp(float x, float y) {
    scroll_.EndScrollbarDrag();
    if (auto* input = Input(focus_); input != nullptr) {
        input->mouse_selecting = false;
    }
    const BatchField released = pressed_;
    pressed_ = BatchField::None;
    if (released != BatchField::None && Enabled(released) && FieldRect(released).contains(x, y)) {
        Activate(released);
    }
}

void BatchDialog::CycleFocus(bool shift) {
    std::size_t idx = 0;
    for (std::size_t i = 0; i < kBatchDefs.size(); ++i) {
        if (kBatchDefs.at(i).id == focus_) {
            idx = i;
            break;
        }
    }
    for (std::size_t step = 0; step < kBatchDefs.size(); ++step) {
        idx = shift ? ((idx + kBatchDefs.size() - 1U) % kBatchDefs.size())
                    : ((idx + 1U) % kBatchDefs.size());
        const BatchField candidate = kBatchDefs.at(idx).id;
        if (Enabled(candidate)) {
            Focus(candidate, Input(candidate) != nullptr);
            return;
        }
    }
}

void BatchDialog::EditKey(TextInputState& input, std::uint32_t key, bool ctrl, bool shift) {
    auto* const hwnd = host_.Window().Hwnd();
    const TextInputKeyCallbacks clipboard{
        .get_clipboard = [hwnd] { return Win32Window::GetClipboardText(hwnd); },
        .set_clipboard =
            [hwnd](std::string_view value) { Win32Window::SetClipboardText(hwnd, value); },
    };
    bool modified = false;
    if (HandleTextInputKey(input, key, ctrl, shift, clipboard, &modified)) {
        cursor_visible_ = true;
        if (modified && focus_ == BatchField::SaveDir) {
            form_.custom_dir = true;
        }
        error_text_.clear();
    }
}

void BatchDialog::Key(std::uint32_t key, bool ctrl, bool shift) {
    if (key == VK_ESCAPE) {
        if (dropdown_.open) {
            dropdown_.Close();
        } else {
            Close();
        }
        return;
    }
    if (dropdown_.open && (key == VK_UP || key == VK_DOWN || key == VK_RETURN)) {
        if (key == VK_RETURN) {
            form_.SelectCategory(dropdown_.selected_index);
            dropdown_.Close();
        } else if (!dropdown_.options.empty()) {
            const std::size_t n = dropdown_.options.size();
            dropdown_.selected_index = (key == VK_DOWN) ? ((dropdown_.selected_index + 1U) % n)
                                                        : ((dropdown_.selected_index + n - 1U) % n);
        }
        return;
    }
    if (key == VK_TAB) {
        keyboard_focus_ = true;
        CycleFocus(shift);
        return;
    }
    if (key == VK_RETURN) {
        if (focus_ == BatchField::Pattern) {
            Activate(BatchField::Expand);
        } else if (focus_ == BatchField::Cancel) {
            Close();
        } else if (focus_ == BatchField::Later) {
            Submit(false);
        } else if (Enabled(BatchField::StartAll)) {
            Submit(true);
        }
        return;
    }
    if (auto* input = Input(focus_); input != nullptr) {
        EditKey(*input, key, ctrl, shift);
        return;
    }
    if (key == VK_SPACE) {
        Activate(focus_);
    }
}

void BatchDialog::DrawList(SkCanvas* canvas) const {
    const SkRect list = FieldRect(BatchField::List);
    DrawInsetListFrame(canvas, list, palette_);
    if (form_.items.empty()) {
        (void)DrawWrappedTextBox(
            canvas, "Enter a wildcard pattern, paste URLs, or import a .txt/.ef2 file.",
            fonts_.ui, palette_.text_muted, list.makeInset(12.0F, 8.0F), TextAlign::Center,
            VerticalAlign::Center);
        return;
    }
    const SkRect inner = list.makeInset(1.0F, 1.0F);
    const float row_w = inner.width() - (scroll_.MaxScroll() > 0.0F ? 12.0F : 0.0F);
    canvas->save();
    canvas->clipRect(inner);
    for (std::size_t i = 0; i < form_.items.size(); ++i) {
        const float y = inner.top() + (static_cast<float>(i) * kRowH) - scroll_.offset_y;
        if (y + kRowH < inner.top() || y > inner.bottom()) {
            continue;
        }
        const auto& item = form_.items.at(i);
        const SkRect row = SkRect::MakeXYWH(inner.left(), y, row_w, kRowH);
        if (row.contains(mouse_x_, mouse_y_)) {
            SkPaint hover_bg;
            hover_bg.setColor(ToSkColor(palette_.bg_elevated));
            canvas->drawRect(row, hover_bg);
        }
        DrawCheckbox(canvas, SkRect::MakeXYWH(row.left() + 8.0F, y, 160.0F, kRowH), item.selected,
                     item.display_name, fonts_.ui, palette_);
        DrawTextBox(canvas, item.entry.url, fonts_.caption, palette_.text_muted,
                    SkRect::MakeLTRB(row.left() + 174.0F, y, row.right() - 8.0F, y + kRowH),
                    TextAlign::Left, true);
    }
    DrawScrollbar(canvas, inner, scroll_, mouse_x_, mouse_y_, palette_);
    canvas->restore();
}

void BatchDialog::RenderOffscreen(SkCanvas* canvas, float width, float height) {
    if (canvas == nullptr) {
        return;
    }
    DrawTextBox(canvas, "URL / Pattern", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(16.0F, 16.0F, 88.0F, 26.0F), TextAlign::Left, false);
    DrawTextBox(canvas, "Save to", fonts_.ui, palette_.text_secondary,
                SkRect::MakeXYWH(160.0F, 340.0F, 52.0F, 26.0F), TextAlign::Left, false);

    std::string stats = std::format("{} of {} selected", form_.SelectedCount(), form_.items.size());
    if (form_.invalid_lines > 0U) {
        stats += std::format(", {} skipped", form_.invalid_lines);
    }
    if (form_.truncated) {
        stats += ", capped at 1000";
    }
    (void)DrawWrappedTextBox(canvas, stats, fonts_.caption, palette_.text_muted,
                             SkRect::MakeXYWH(256.0F, 48.0F, 308.0F, 30.0F), TextAlign::Right,
                             VerticalAlign::Center);

    DrawList(canvas);
    if (keyboard_focus_ && focus_ == BatchField::List) {
        DrawFocusRing(canvas, FieldRect(BatchField::List), palette_, 1.5F, 2.0F);
    }

    for (const auto& def : kBatchDefs) {
        if (def.id == BatchField::List || def.id == BatchField::Later ||
            def.id == BatchField::StartAll || def.id == BatchField::Cancel) {
            continue;
        }
        const bool enabled = Enabled(def.id);
        const bool hover = enabled && def.rect.contains(mouse_x_, mouse_y_);
        if (auto* input = Input(def.id); input != nullptr) {
            DrawSearchInput(canvas, def.rect, *input, fonts_.ui, palette_, cursor_visible_, false,
                            true);
        } else if (def.id == BatchField::Category) {
            DrawDropdownTrigger(canvas, def.rect, form_.category_options.at(form_.category_index),
                                fonts_.ui, palette_, hover, dropdown_.open, enabled);
            if (keyboard_focus_ && focus_ == def.id) {
                DrawFocusRing(canvas, def.rect, palette_);
            }
        } else {
            const bool down = pressed_ == def.id && hover;
            DrawToolbarButton(canvas, def.rect, def.label, fonts_.ui, palette_, hover && !down,
                              down, enabled, false);
            if (keyboard_focus_ && focus_ == def.id) {
                DrawFocusRing(canvas, def.rect, palette_);
            }
        }
    }

    DrawClassicDialogFooter(canvas, width, height, palette_, error_text_, &fonts_.ui,
                            BatchInfo(BatchField::Later).rect.left() - 8.0F);
    for (const BatchField btn : {BatchField::Later, BatchField::StartAll, BatchField::Cancel}) {
        const auto& def = BatchInfo(btn);
        const bool enabled = Enabled(btn);
        const bool hover = enabled && def.rect.contains(mouse_x_, mouse_y_);
        const bool down = pressed_ == btn && hover;
        DrawToolbarButton(canvas, def.rect, def.label, fonts_.ui, palette_, hover && !down, down,
                          enabled, btn == BatchField::StartAll);
        if (keyboard_focus_ && focus_ == btn) {
            DrawFocusRing(canvas, def.rect, palette_);
        }
    }
    DrawDropdownPopup(canvas, dropdown_, mouse_x_, mouse_y_, fonts_.ui, palette_);
}

} // namespace rdm
