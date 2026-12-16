#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>

#include "engine/file_naming.hpp"

TEST(FileNamingTest, SanitizesIllegalCharsAndWindowsReservedDeviceNames) {
    EXPECT_EQ(rdm::SanitizeFilename("foo<bar>:baz?.iso"), "foo_bar__baz_.iso");
    EXPECT_EQ(rdm::SanitizeFilename("CON.txt"), "_CON.txt");
    EXPECT_EQ(rdm::SanitizeFilename("nul"), "_nul");
    EXPECT_EQ(rdm::SanitizeFilename("trailing...   "), "trailing");
    EXPECT_EQ(rdm::SanitizeFilename("..."), "download");
}

TEST(FileNamingTest, ResolvesUniquePathWithNumericSuffix) {
    const auto dir = std::filesystem::temp_directory_path() / "rdm_test_file_naming";
    std::filesystem::remove_all(dir);
    std::filesystem::create_directories(dir);

    const auto first = rdm::ResolveUniquePath(dir, "archive.zip");
    EXPECT_EQ(first.filename(), "archive.zip");
    {
        std::ofstream f(first);
        f << "x";
    }
    const auto second = rdm::ResolveUniquePath(dir, "archive.zip");
    EXPECT_EQ(second.filename(), "archive (1).zip");

    std::filesystem::remove_all(dir);
}

TEST(FileNamingTest, AppliesExtendedLengthPrefix) {
    const auto extended = rdm::ToExtendedLengthPath(std::filesystem::path(LR"(C:\downloads\file.bin)"));
    EXPECT_EQ(extended.wstring(), LR"(\\?\C:\downloads\file.bin)");
}
