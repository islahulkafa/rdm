#include "ui/layout/settings_form.hpp"

#include <gtest/gtest.h>

#include <string>
#include <vector>

namespace {

using rdm::AppSettings;
using rdm::SettingsForm;

TEST(CategoryRulesTest, ParsesAndFormatsExtensionsInFirstSeenOrder) {
    EXPECT_EQ(SettingsForm::ParseExtensionsList(" .ZIP; .rar\t7Z\r\nzip, ..RAR, ; ."),
              (std::vector<std::string>{"zip", "rar", "7z"}));
    EXPECT_EQ(SettingsForm::FormatExtensionsList({"zip", "rar", "7z"}), "zip, rar, 7z");
}

TEST(CategoryRulesTest, RejectsInvalidAndDuplicateNewCategories) {
    const auto saved = AppSettings::Defaults(L"C:\\Downloads");
    SettingsForm form(saved);
    EXPECT_FALSE(form.AddCategory(" \t", {"ttf"}, {}));
    EXPECT_FALSE(form.AddCategory(" mUsIC ", {}, {}));
    EXPECT_FALSE(form.AddCategory("../Fonts", {}, {}));
    EXPECT_FALSE(form.AddCategory("NUL", {}, {}));
    EXPECT_FALSE(form.AddCategory("Fonts", {"*.ttf"}, {}));
    EXPECT_FALSE(form.AddCategory("Fonts", {"tt/f"}, {}));
    EXPECT_FALSE(form.Changed());
}

TEST(CategoryRulesTest, CustomFoldersRequireAnAbsoluteWindowsPathOrBlank) {
    const auto saved = AppSettings::Defaults(L"C:\\Downloads");
    SettingsForm form(saved);
    EXPECT_FALSE(form.AddCategory("Fonts", {}, L"C:relative"));
    EXPECT_FALSE(form.AddCategory("Fonts", {}, L"C:\\bad|dir"));
    EXPECT_FALSE(form.AddCategory("Fonts", {}, L"\\\\server"));
    EXPECT_FALSE(form.AddCategory("Fonts", {}, L"\\root-relative"));
    ASSERT_TRUE(form.AddCategory("Fonts", {}, L"C:\\Fonts"));
    EXPECT_FALSE(form.UpdateCategory(saved.categories.size(), "Fonts", {}, L"bad"));
    EXPECT_TRUE(form.UpdateCategory(saved.categories.size(), "Fonts", {}, L"\\\\server\\share"));
    EXPECT_TRUE(form.UpdateCategory(saved.categories.size(), "Fonts", {}, {}));
}

TEST(CategoryRulesTest, BuiltInNamesAndRowsAreProtectedButRulesRemainEditable) {
    const auto saved = AppSettings::Defaults(L"C:\\Downloads");
    SettingsForm form(saved);
    EXPECT_TRUE(SettingsForm::IsProtectedCategory("gEnEraL"));
    EXPECT_FALSE(form.DeleteCategory(0));
    EXPECT_FALSE(form.DeleteCategory(3));
    ASSERT_TRUE(form.UpdateCategory(0, "Other", {"misc"}, L"E:\\Other"));
    ASSERT_TRUE(form.UpdateCategory(3, "Audio", {"opus"}, L"E:\\Audio"));
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->categories.at(0).name, "General");
    EXPECT_EQ(next->CategorizeFilename("file.misc"), "General");
    EXPECT_EQ(next->SaveDirForCategory("General"), L"E:\\Other");
    EXPECT_EQ(next->categories.at(3).name, "Music");
    EXPECT_EQ(next->CategorizeFilename("file.opus"), "Music");
    EXPECT_EQ(next->SaveDirForCategory("Music"), L"E:\\Audio");
}

TEST(CategoryRulesTest, CustomRulesRoundTripAndCanBeReverted) {
    const auto saved = AppSettings::Defaults(L"C:\\Downloads");
    SettingsForm form(saved);
    const auto index = saved.categories.size();
    ASSERT_TRUE(form.AddCategory(" Fonts ", {"ttf"}, {}));
    EXPECT_EQ(form.Destination(index), L"C:\\Downloads\\Fonts");
    EXPECT_FALSE(form.UpdateCategory(index, "General", {}, {}));
    ASSERT_TRUE(form.UpdateCategory(index, "Typefaces", {"otf"}, L"D:\\Fonts"));
    EXPECT_TRUE(form.Changed());
    const auto next = form.Build(saved);
    ASSERT_TRUE(next);
    EXPECT_EQ(next->CategorizeFilename("file.otf"), "Typefaces");
    EXPECT_EQ(next->SaveDirForCategory("Typefaces"), L"D:\\Fonts");
    EXPECT_FALSE(SettingsForm(*next).Changed());
    EXPECT_EQ(form.saved.categories.size(), index);
    EXPECT_FALSE(form.DeleteCategory(index + 1));
    EXPECT_TRUE(form.DeleteCategory(index));
    EXPECT_FALSE(form.Changed());
}

} // namespace
