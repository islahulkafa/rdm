#include <gtest/gtest.h>

#include <filesystem>

#include "ui/layout/batch_form.hpp"
#include "ui/layout/complete_summary.hpp"
#include "ui/layout/progress_layout.hpp"
#include "ui/layout/properties_form.hpp"
#include "ui/layout/remove_summary.hpp"
#include "ui/layout/scheduler_form.hpp"
#include "ui/layout/settings_form.hpp"
#include "ui/layout/table_model.hpp"
#include "ui/layout/theme.hpp"
#include "ui/layout/ui_state.hpp"
#include "ui/layout/widget_state.hpp"
#include "ui/layout/yoga_node.hpp"

TEST(ProgressLayoutTest, SuppressesUnknownPercentAndClampsKnownProgress) {
    rdm::DownloadItemSnapshot item;
    item.filename = "archive.zip";
    item.downloaded_bytes = 425;
    EXPECT_EQ(rdm::ProgressTitle(item), "archive.zip");
    EXPECT_FALSE(rdm::ProgressFraction(item));
    item.total_size = 0;
    EXPECT_EQ(rdm::ProgressTitle(item), "archive.zip");
    item.total_size = 1000;
    EXPECT_EQ(rdm::ProgressTitle(item), "42.5% - archive.zip");
    item.downloaded_bytes = 1100;
    EXPECT_EQ(rdm::ProgressFraction(item), 1.0);
}

TEST(ProgressLayoutTest, ConfirmsOnlyWhenCancellationRisksProgress) {
    rdm::DownloadItemSnapshot item;
    item.state = rdm::TaskState::Downloading;
    EXPECT_FALSE(rdm::ConfirmProgressCancel(item));
    item.downloaded_bytes = 512;
    EXPECT_TRUE(rdm::ConfirmProgressCancel(item));
    item.resumable = true;
    EXPECT_FALSE(rdm::ConfirmProgressCancel(item));
    item.resumable = false;
    item.state = rdm::TaskState::Completed;
    EXPECT_FALSE(rdm::ConfirmProgressCancel(item));
}

TEST(ProgressLayoutTest, ExpansionPreservesActions) {
    using enum rdm::ProgressControl;
    const rdm::ProgressLayout compact{};
    const rdm::ProgressLayout expanded{.expanded = true};
    EXPECT_LT(compact.Height(), expanded.Height());
    for (const auto action : {Details, OpenFolder, CopyUrl, Toggle, Cancel, Hide}) {
        const auto button = compact.Bounds(action);
        EXPECT_EQ(button.y, expanded.Bounds(action).y);
        EXPECT_EQ(compact.HitTest(button.x + 1, button.y + 1), action);
        EXPECT_LE(button.y + button.h, compact.Height());
    }
}

TEST(ProgressLayoutTest, CanConfirmCancelWhileVerifyingWithoutEnablingPause) {
    rdm::DownloadItemSnapshot item;
    item.state = rdm::TaskState::Verifying;
    item.downloaded_bytes = 1024;
    rdm::ProgressLayout layout;
    EXPECT_FALSE(layout.Enabled(rdm::ProgressControl::Toggle, item));
    layout.confirming_cancel = rdm::ConfirmProgressCancel(item);
    EXPECT_TRUE(layout.Enabled(rdm::ProgressControl::Toggle, item));
    EXPECT_EQ(layout.Next(rdm::ProgressControl::Cancel, item, true), rdm::ProgressControl::Toggle);
}

TEST(ProgressLayoutTest, KeyboardSkipsUnavailableActions) {
    using enum rdm::ProgressControl;
    rdm::DownloadItemSnapshot item;
    item.state = rdm::TaskState::Downloading;
    rdm::ProgressLayout layout;
    EXPECT_EQ(layout.Next(Hide, item, false), Details);
    EXPECT_EQ(layout.Next(Details, item, true), Hide);
    item.state = rdm::TaskState::Completed;
    EXPECT_EQ(layout.Next(Details, item, false), Hide);
    item.url = "https://example.test/archive.zip";
    item.save_dir = L"C:\\Downloads";
    EXPECT_EQ(layout.Next(Details, item, false), OpenFolder);
    EXPECT_EQ(layout.Next(OpenFolder, item, false), CopyUrl);
    EXPECT_EQ(layout.Next(CopyUrl, item, false), Hide);
    layout.confirming_cancel = true;
    EXPECT_FALSE(layout.Enabled(OpenFolder, item));
    EXPECT_FALSE(layout.Enabled(CopyUrl, item));
    item.state = rdm::TaskState::Failed;
    EXPECT_EQ(rdm::ProgressToggleLabel(item.state), "Retry");
    item.state = rdm::TaskState::Paused;
    EXPECT_EQ(rdm::ProgressToggleLabel(item.state), "Resume");
}

TEST(SettingsFormTest, PreviewsStandardFoldersAndKeepsOverridesUntilReset) {
    auto saved = rdm::AppSettings::Defaults(L"C:\\Downloads");
    saved.categories.at(3).save_dir = L"E:\\Audio";
    rdm::SettingsForm form(saved);
    form.folder.SetText("D:\\Files");
    EXPECT_EQ(form.Destination(0), L"D:\\Files\\General");
    EXPECT_EQ(form.Destination(3), L"E:\\Audio");
    form.ResetFolder(3);
    form.folder.SetText("D:\\Other");
    EXPECT_EQ(form.Destination(3), L"D:\\Other\\Music");
    EXPECT_EQ(saved.categories.at(3).save_dir, L"E:\\Audio");
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->categories.at(3).save_dir, form.Destination(3));
    EXPECT_EQ(next->categories.at(3).extensions, saved.categories.at(3).extensions);
}

TEST(SettingsFormTest, ApplyBaselineIgnoresRevertedAndDisabledEdits) {
    auto saved = rdm::AppSettings::Defaults(L"C:\\Downloads");
    rdm::SettingsForm form(saved);
    EXPECT_FALSE(form.Changed());
    form.concurrent.SetText("5");
    EXPECT_TRUE(form.Changed());
    form.concurrent.SetText("3");
    form.speed.SetText("invalid");
    form.port.SetText("invalid");
    EXPECT_FALSE(form.Changed());
    form.theme = rdm::ThemeMode::Dark;
    saved.scheduler.enabled = true;
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_TRUE(next->scheduler.enabled);
    EXPECT_EQ(next->theme_mode, rdm::ThemeMode::Dark);
    EXPECT_FALSE(rdm::SettingsForm(*next).Changed());
}

TEST(SettingsFormTest, ValidatesOnlyManualProxyFields) {
    using enum rdm::Setting;
    const auto saved = rdm::AppSettings::Defaults(L"C:\\Downloads");
    rdm::SettingsForm form(saved);
    EXPECT_TRUE(form.Build(saved));
    form.mode = rdm::ProxyMode::System;
    EXPECT_TRUE(form.Build(saved));
    form.mode = rdm::ProxyMode::Http;
    EXPECT_EQ(form.Invalid(), Host);
    form.host.SetText("localhost");
    EXPECT_EQ(form.Invalid(), Port);
    form.port.SetText("65536");
    EXPECT_EQ(form.Invalid(), Port);
    form.port.SetText("65535");
    form.mode = rdm::ProxyMode::Socks5;
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->proxy.port, 65535);
}

TEST(SettingsFormTest, EnforcesCountAndSpeedBounds) {
    using enum rdm::Setting;
    const auto saved = rdm::AppSettings::Defaults(L"C:\\Downloads");
    rdm::SettingsForm form(saved);
    form.concurrent.SetText("17");
    EXPECT_EQ(form.Invalid(), Concurrent);
    form.Step(Concurrent, 1);
    EXPECT_EQ(form.concurrent.text, "16");
    form.connections.SetText("0");
    EXPECT_EQ(form.Invalid(), Connections);
    form.Step(Connections, -1);
    EXPECT_EQ(form.connections.text, "1");
    form.limited = true;
    form.speed.SetText("9007199254740992");
    EXPECT_EQ(form.Invalid(), Speed);
    form.speed.SetText("0");
    EXPECT_EQ(form.Invalid(), Speed);
    form.speed.SetText("256");
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->global_speed_limit_bps, 262144U);
}

TEST(DownloadCompleteTest, FormatsFileBadgeSummaryAndElapsed) {
    const auto light = rdm::ThemePalette::Light();
    const auto zip = rdm::ResolveFileBadge("archive.zip", "https://example.com/archive.zip", light);
    EXPECT_EQ(zip.badge_text, "ZIP");
    EXPECT_EQ(zip.type_label, "ZIP Archive");
    EXPECT_EQ(zip.badge_color.r, light.icon_orange.r);

    const auto fallback = rdm::ResolveFileBadge("", "https://example.com/path/setup.exe?v=1", light);
    EXPECT_EQ(fallback.badge_text, "EXE");
    EXPECT_EQ(fallback.type_label, "Application");

    EXPECT_EQ(rdm::FormatElapsedDuration(100, 114), "14s");
    EXPECT_EQ(rdm::FormatElapsedDuration(100, 225), "2m 5s");
    EXPECT_EQ(rdm::FormatElapsedDuration(100, 3760), "1h 1m");
    EXPECT_EQ(rdm::FormatElapsedDuration(100, 100), "");
    EXPECT_EQ(rdm::FormatElapsedDuration(0, 200), "");

    EXPECT_EQ(rdm::FormatCompleteSummary("archive.zip", "https://example.com/archive.zip",
                                         1024ULL * 1024ULL, 100, 114, light),
              "ZIP Archive, 1.00 MiB, 14s");
    EXPECT_EQ(rdm::FormatCompleteSummary("archive.zip", "https://example.com/archive.zip",
                                         1024ULL * 1024ULL, 0, 0, light),
              "ZIP Archive, 1.00 MiB");
}

TEST(DownloadCompleteTest, ExtractsFolderAndCyclesEnabledControls) {
    using enum rdm::CompleteControl;
    EXPECT_EQ(rdm::CompleteFolderUtf8(L"C:\\Users\\demo\\Downloads\\archive.zip"),
              "C:\\Users\\demo\\Downloads");
    EXPECT_EQ(rdm::CompleteFolderUtf8(L"archive.zip"), "archive.zip");
    EXPECT_EQ(rdm::CompleteFolderUtf8(std::filesystem::path{}), "");

    EXPECT_EQ(rdm::NextCompleteControl(FolderInput, true), UrlInput);
    EXPECT_EQ(rdm::NextCompleteControl(UrlInput, true), Open);
    EXPECT_EQ(rdm::NextCompleteControl(Close, true), FolderInput);
    EXPECT_EQ(rdm::PrevCompleteControl(FolderInput, true), Close);

    // Without a valid path, file actions are skipped cleanly
    EXPECT_EQ(rdm::NextCompleteControl(UrlInput, false), Close);
    EXPECT_EQ(rdm::PrevCompleteControl(Close, false), UrlInput);
}

TEST(PropertiesFormTest, PreservesCategoryRemovedFromSettings) {
    rdm::DownloadRecord record;
    record.category = "Former Category";
    record.url = "https://example.test/file";
    rdm::PropertiesForm form(record, rdm::AppSettings::Defaults(L"C:\\Downloads"));
    EXPECT_FALSE(form.Changed());
    form.connections.SetText("4");
    const auto patch = form.BuildPatch();
    ASSERT_TRUE(patch);
    EXPECT_EQ(patch->category, record.category);
}

TEST(PropertiesFormTest, ValidatesUrlLimitsAndCompletedReadOnlyState) {
    using enum rdm::PropField;
    const auto settings = rdm::AppSettings::Defaults(L"C:\\Downloads");
    rdm::DownloadRecord rec;
    rec.id = 42;
    rec.url = "https://example.com/file.zip";
    rec.filename = "file.zip";
    rec.category = "Compressed";
    rec.state = rdm::TaskState::Paused;
    rec.priority = rdm::DownloadPriority::Normal;
    rec.speed_limit_bps = 524288; // 512 KiB/s
    rec.max_connections = 8;

    rdm::PropertiesForm form(rec, settings);
    EXPECT_FALSE(form.Changed());
    EXPECT_TRUE(form.CanResume());
    EXPECT_FALSE(form.Completed());
    EXPECT_EQ(form.speed.text, "512");
    EXPECT_EQ(form.connections.text, "8");

    form.url.SetText("not-a-url");
    EXPECT_EQ(form.Invalid(), Url);
    EXPECT_FALSE(form.BuildPatch().has_value());

    form.url.SetText("https://cdn.example.com/fresh.zip");
    form.speed.SetText("0");
    form.connections.SetText("99");
    EXPECT_EQ(form.Invalid(), Connections);
    form.StepConnections(1);
    EXPECT_EQ(form.connections.text, "32");
    form.priority_index = 2; // High
    EXPECT_TRUE(form.Changed());

    const auto patch = form.BuildPatch();
    ASSERT_TRUE(patch.has_value());
    EXPECT_EQ(patch->url, "https://cdn.example.com/fresh.zip");
    EXPECT_EQ(patch->speed_limit_bps, 0U);
    EXPECT_EQ(patch->max_connections, 32U);
    EXPECT_EQ(patch->priority, rdm::DownloadPriority::High);

    rec.state = rdm::TaskState::Completed;
    rdm::PropertiesForm done_form(rec, settings);
    EXPECT_TRUE(done_form.Completed());
    EXPECT_FALSE(done_form.CanResume());
    EXPECT_EQ(done_form.Invalid(), None);
}

TEST(BatchFormTest, ExpandsPatternManagesSelectionAndBuildsRequests) {
    const auto settings = rdm::AppSettings::Defaults(L"C:\\Downloads");
    rdm::BatchForm form(settings);
    form.pattern_input.SetText("https://example.com/archive[01-03].zip");
    form.ExpandPattern();

    ASSERT_EQ(form.items.size(), 3U);
    EXPECT_EQ(form.items[0].display_name, "archive01.zip");
    EXPECT_EQ(form.SelectedCount(), 3U);

    form.Toggle(1);
    EXPECT_EQ(form.SelectedCount(), 2U);

    form.SelectCategory(2); // Compressed (Auto=0, General=1, Compressed=2)
    EXPECT_EQ(form.save_dir_input.text, "C:\\Downloads\\Compressed");

    const auto reqs = form.BuildRequests(false);
    ASSERT_EQ(reqs.size(), 2U);
    EXPECT_EQ(reqs[0].url, "https://example.com/archive01.zip");
    EXPECT_EQ(reqs[1].url, "https://example.com/archive03.zip");
    EXPECT_EQ(reqs[0].category, "Compressed");
    EXPECT_FALSE(reqs[0].start_immediately);

    form.ClearSelection();
    EXPECT_EQ(form.SelectedCount(), 0U);
    form.SelectAll();
    EXPECT_EQ(form.SelectedCount(), 3U);
}

TEST(SchedulerFormTest, ValidatesEnabledFieldsSummarizesWindowsAndPreservesSettings) {
    using enum rdm::SchedField;
    auto base = rdm::AppSettings::Defaults(L"C:\\Downloads");
    base.max_concurrent_downloads = 6;
    base.scheduler.enabled = false;
    base.scheduler.start_minute = 22 * 60;
    base.scheduler.stop_minute = 6 * 60;
    base.scheduler.days_mask = 0x7F;
    base.scheduler.post_action = rdm::PostQueueAction::None;

    rdm::SchedulerForm form(base);
    EXPECT_FALSE(form.Changed());
    EXPECT_EQ(form.Invalid(), None);
    EXPECT_EQ(form.WindowSummary(), "");

    // Disabled fields ignore invalid edits and allow Save
    form.start.SetText("99:99");
    form.days_mask = 0;
    EXPECT_EQ(form.Invalid(), None);
    EXPECT_FALSE(form.Changed());

    // Enable schedule -> validates Start, Stop, Days, and conditional Command
    form.enabled = true;
    EXPECT_TRUE(form.Changed());
    EXPECT_EQ(form.Invalid(), Start);

    form.start.SetText("22:00");
    form.stop.SetText("06:00");
    EXPECT_EQ(form.Invalid(), Days);
    EXPECT_EQ(form.WindowSummary(), "Overnight: 22:00 to 06:00");

    form.ToggleDay(1); // Mon
    EXPECT_EQ(form.Invalid(), None);

    form.stop.SetText("22:00");
    EXPECT_EQ(form.WindowSummary(), "All day");
    form.stop.SetText("23:30");
    EXPECT_EQ(form.WindowSummary(), "Daily: 22:00 to 23:30");

    form.action_index = static_cast<std::size_t>(rdm::PostQueueAction::RunCommand);
    EXPECT_EQ(form.Invalid(), Command);
    form.command.SetText("C:\\Tools\\notify.bat");
    EXPECT_EQ(form.Invalid(), None);

    const auto built = form.Build(base);
    ASSERT_TRUE(built.has_value());
    EXPECT_EQ(built->max_concurrent_downloads, 6U);
    EXPECT_TRUE(built->scheduler.enabled);
    EXPECT_EQ(built->scheduler.start_minute, 22U * 60U);
    EXPECT_EQ(built->scheduler.stop_minute, 23U * 60U + 30U);
    EXPECT_EQ(built->scheduler.days_mask, 0x02U);
    EXPECT_EQ(built->scheduler.post_action, rdm::PostQueueAction::RunCommand);
    EXPECT_EQ(built->scheduler.post_command, "C:\\Tools\\notify.bat");
    EXPECT_FALSE(rdm::SchedulerForm(*built).Changed());
}

TEST(RemoveSummaryTest, FormatsHeadlineDetailsAndCyclesControls) {
    rdm::RemoveRequestInfo single;
    single.ids = {1};
    single.filenames = {"archive.zip"};
    single.active_count = 0;
    EXPECT_EQ(rdm::BuildRemoveHeadline(single), "Remove \"archive.zip\" from the list?");
    EXPECT_EQ(rdm::BuildRemoveDetail(single), "");

    rdm::RemoveRequestInfo single_active = single;
    single_active.active_count = 1;
    EXPECT_EQ(rdm::BuildRemoveDetail(single_active), "This active download will be stopped.");

    rdm::RemoveRequestInfo multi;
    multi.ids = {1, 2, 3, 4};
    multi.filenames = {"a.zip", "b.iso", "c.exe", "d.pdf"};
    multi.active_count = 2;
    EXPECT_EQ(rdm::BuildRemoveHeadline(multi), "Remove 4 downloads from the list?");
    EXPECT_EQ(rdm::BuildRemoveDetail(multi),
              "2 active downloads will be stopped. Files: a.zip, b.iso, and 2 more.");

    using enum rdm::RemoveControl;
    EXPECT_EQ(rdm::NextRemoveControl(DeleteFiles), Remove);
    EXPECT_EQ(rdm::NextRemoveControl(Remove), Cancel);
    EXPECT_EQ(rdm::NextRemoveControl(Cancel), DeleteFiles);
    EXPECT_EQ(rdm::PrevRemoveControl(DeleteFiles), Cancel);
}

TEST(UiThemeTest, MeetsWcagContrastForDarkAndLightPalettes) {
    for (const auto& palette : {rdm::ThemePalette::Dark(), rdm::ThemePalette::Light()}) {
        EXPECT_GE(rdm::ContrastRatio(palette.text_primary, palette.bg_sidebar), 7.0);
        EXPECT_GE(rdm::ContrastRatio(palette.text_primary, palette.bg_canvas), 7.0);
        EXPECT_GE(rdm::ContrastRatio(palette.text_primary, palette.bg_surface), 7.0);
        EXPECT_GE(rdm::ContrastRatio(palette.text_secondary, palette.bg_surface), 4.5);
        EXPECT_GE(rdm::ContrastRatio(palette.text_muted, palette.bg_surface), 4.5);
        EXPECT_GE(rdm::ContrastRatio(palette.text_muted, palette.bg_sidebar), 4.5);
        EXPECT_GE(rdm::ContrastRatio(palette.text_on_accent, palette.accent_primary), 4.5);
        EXPECT_GE(rdm::ContrastRatio(palette.text_on_accent, palette.bg_selected), 4.5);
        EXPECT_GE(rdm::ContrastRatio(palette.status_downloading, palette.bg_surface), 3.0);
        EXPECT_GE(rdm::ContrastRatio(palette.status_completed, palette.bg_surface), 3.0);
        EXPECT_GE(rdm::ContrastRatio(palette.status_warning, palette.bg_surface), 3.0);
        EXPECT_GE(rdm::ContrastRatio(palette.status_error, palette.bg_surface), 3.0);
    }
}

TEST(UiYogaLayoutTest, ComputesIdmMainWindowLayout) {
    rdm::YogaNode root;
    root.SetFlexDirection(YGFlexDirectionColumn);

    auto toolbar = std::make_unique<rdm::YogaNode>();
    toolbar->SetHeight(56.0F);
    auto* toolbar_ptr = root.AddChild(std::move(toolbar));

    auto body = std::make_unique<rdm::YogaNode>();
    body->SetFlexDirection(YGFlexDirectionRow);
    body->SetFlexGrow(1.0F);

    auto sidebar = std::make_unique<rdm::YogaNode>();
    sidebar->SetWidth(190.0F);
    auto* sidebar_ptr = body->AddChild(std::move(sidebar));

    auto table = std::make_unique<rdm::YogaNode>();
    table->SetFlexGrow(1.0F);
    auto* table_ptr = body->AddChild(std::move(table));

    root.AddChild(std::move(body));

    auto status = std::make_unique<rdm::YogaNode>();
    status->SetHeight(26.0F);
    auto* status_ptr = root.AddChild(std::move(status));

    root.Calculate(1160.0F, 680.0F);
    EXPECT_FLOAT_EQ(toolbar_ptr->AbsoluteRect().h, 56.0F);
    EXPECT_FLOAT_EQ(sidebar_ptr->AbsoluteRect().w, 190.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().x, 190.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().w, 970.0F);
    EXPECT_FLOAT_EQ(table_ptr->AbsoluteRect().h, 680.0F - 56.0F - 26.0F);
    EXPECT_FLOAT_EQ(status_ptr->AbsoluteRect().y, 680.0F - 26.0F);
}

TEST(UiTableAndStateTest, RoundTripsUiStateAndColumnReordering) {
    auto widths = rdm::ComputeTableColumnWidths(1100.0F);
    float sum = 0.0F;
    for (float w : widths) {
        sum += w;
    }
    EXPECT_NEAR(sum, 1100.0F, 2.0F);

    auto order = rdm::kDefaultColumnOrder;
    rdm::ReorderColumn(order, 2, 0);
    EXPECT_EQ(order[0], 2U);

    rdm::UiState st;
    st.window_w = 1280;
    st.window_h = 720;
    st.column_order = order;

    const auto path = std::filesystem::temp_directory_path() / "rdm_test_ui_state.json";
    std::filesystem::remove(path);
    ASSERT_TRUE(rdm::SaveUiStateAtomic(path, st).has_value());
    auto loaded = rdm::LoadUiState(path);
    ASSERT_TRUE(loaded.has_value());
    EXPECT_EQ(loaded->window_w, 1280);
    EXPECT_EQ(loaded->column_order[0], 2U);
    std::filesystem::remove(path);
}

TEST(UiWidgetStateTest, HandlesTextEditingUndoAndTaskbarSummary) {
    rdm::TextInputState input("", "URL");
    input.Focus();
    input.InsertText("https://example.com");
    EXPECT_EQ(input.text, "https://example.com");
    input.MoveWordLeft(true);
    input.Backspace();
    EXPECT_EQ(input.text, "https://example.");
    EXPECT_TRUE(input.Undo());
    EXPECT_EQ(input.text, "https://example.com");
    input.SelectWordAt(input.text.size());
    EXPECT_EQ(input.SelectedText(), "com");
    input.SetText("alpha \xC3\xA9");
    input.MoveLeft(false);
    EXPECT_EQ(input.cursor, 6U);

    const rdm::TaskbarDownloadInput items[] = {
        {.is_downloading = true, .downloaded_bytes = 50, .total_bytes = 100},
        {.is_complete = true, .downloaded_bytes = 200, .total_bytes = 200},
    };
    const auto tb = rdm::ComputeTaskbarProgress(items);
    EXPECT_EQ(tb.mode, rdm::TaskbarProgressMode::Normal);
    EXPECT_EQ(tb.completed, 50U);
    EXPECT_EQ(tb.total, 100U);
}

TEST(TableKeyboardNavTest, ComputesNextRowAndClampsBounds) {
    using rdm::ComputeNextRowIndex;
    using rdm::RowNavKey;

    EXPECT_FALSE(ComputeNextRowIndex(std::nullopt, 0U, 5U, RowNavKey::Down).has_value());
    EXPECT_FALSE(ComputeNextRowIndex(0U, 0U, 5U, RowNavKey::End).has_value());

    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::Down), 0U);
    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::Home), 0U);
    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::PageDown), 0U);
    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::PageUp), 0U);
    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::Up), 9U);
    EXPECT_EQ(ComputeNextRowIndex(std::nullopt, 10U, 4U, RowNavKey::End), 9U);

    EXPECT_EQ(ComputeNextRowIndex(0U, 10U, 4U, RowNavKey::Up), 0U);
    EXPECT_EQ(ComputeNextRowIndex(9U, 10U, 4U, RowNavKey::Down), 9U);
    EXPECT_EQ(ComputeNextRowIndex(3U, 10U, 4U, RowNavKey::Up), 2U);
    EXPECT_EQ(ComputeNextRowIndex(3U, 10U, 4U, RowNavKey::Down), 4U);
    EXPECT_EQ(ComputeNextRowIndex(2U, 10U, 4U, RowNavKey::PageDown), 6U);
    EXPECT_EQ(ComputeNextRowIndex(8U, 10U, 4U, RowNavKey::PageDown), 9U);
    EXPECT_EQ(ComputeNextRowIndex(6U, 10U, 4U, RowNavKey::PageUp), 2U);
    EXPECT_EQ(ComputeNextRowIndex(2U, 10U, 4U, RowNavKey::PageUp), 0U);
    EXPECT_EQ(ComputeNextRowIndex(5U, 10U, 0U, RowNavKey::PageDown), 6U);
    EXPECT_EQ(ComputeNextRowIndex(5U, 10U, 4U, RowNavKey::Home), 0U);
    EXPECT_EQ(ComputeNextRowIndex(5U, 10U, 4U, RowNavKey::End), 9U);
}

TEST(TableKeyboardNavTest, ScrollsMinimalAmountToRevealRow) {
    using rdm::ScrollOffsetForRow;

    // Row height 24, viewport 100
    EXPECT_FLOAT_EQ(ScrollOffsetForRow(2U, 24.0F, 0.0F, 100.0F), 0.0F);
    EXPECT_FLOAT_EQ(ScrollOffsetForRow(0U, 24.0F, 72.0F, 100.0F), 0.0F);
    EXPECT_FLOAT_EQ(ScrollOffsetForRow(5U, 24.0F, 0.0F, 100.0F), 44.0F);
    EXPECT_FLOAT_EQ(ScrollOffsetForRow(1U, 24.0F, 48.0F, 100.0F), 24.0F);
    EXPECT_FLOAT_EQ(ScrollOffsetForRow(3U, 24.0F, 40.0F, 100.0F), 40.0F);
}
