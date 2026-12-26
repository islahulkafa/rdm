#include <gtest/gtest.h>

#include <array>
#include <string>
#include <string_view>
#include <vector>

#include "engine/batch_parser.hpp"

namespace {

TEST(BatchParserTest, ExpandsPaddedNumericRange) {
    const std::vector<std::string> expected{
        "https://example.test/part01.zip", "https://example.test/part02.zip",
        "https://example.test/part03.zip", "https://example.test/part04.zip",
        "https://example.test/part05.zip"};
    EXPECT_EQ(rdm::ExpandWildcardUrl("https://example.test/part[01-05].zip"), expected);
}

TEST(BatchParserTest, ExpandsUnpaddedNumericRange) {
    const std::vector<std::string> expected{
        "https://example.test/file1", "https://example.test/file2", "https://example.test/file3"};
    EXPECT_EQ(rdm::ExpandWildcardUrl("https://example.test/file[1-3]"), expected);
}

TEST(BatchParserTest, ExpandsAlphabeticRange) {
    const std::vector<std::string> expected{
        "https://example.test/chapter-a", "https://example.test/chapter-b",
        "https://example.test/chapter-c", "https://example.test/chapter-d"};
    EXPECT_EQ(rdm::ExpandWildcardUrl("https://example.test/chapter-[a-d]"), expected);
}

TEST(BatchParserTest, LeavesReversedAndMalformedRangesLiteralInPaths) {
    for (const std::string_view url :
         {"https://example.test/file[3-1]", "https://example.test/file[d-a]",
          "https://example.test/file[1-]", "https://example.test/file[1-3"}) {
        SCOPED_TRACE(url);
        const std::vector<std::string> expected{std::string(url)};
        EXPECT_EQ(rdm::ExpandWildcardUrl(url), expected);
    }
}

TEST(BatchParserTest, CapsExpansionAcrossMultipleRanges) {
    const std::vector<std::string> expected{"https://example.test/a1", "https://example.test/a2",
                                            "https://example.test/b1"};
    EXPECT_EQ(rdm::ExpandWildcardUrl("https://example.test/[a-d][1-2]", 3), expected);
    EXPECT_TRUE(rdm::ExpandWildcardUrl("https://example.test/[a-d][1-2]", 0).empty());
}

TEST(BatchParserTest, ParsesPlainListAndCountsOnlyInvalidLines) {
    const auto parsed = rdm::ParseBatchText(" \t\r\n"
                                            "  # comment\r\n"
                                            " https://example.test/a \r\n"
                                            "not a URL\n"
                                            "https://example.test/a\n"
                                            "ftp://example.test/file\n"
                                            "http://example.test/b");
    ASSERT_EQ(parsed.entries.size(), 2U);
    EXPECT_EQ(parsed.entries[0].url, "https://example.test/a");
    EXPECT_EQ(parsed.entries[1].url, "http://example.test/b");
    EXPECT_EQ(parsed.invalid_lines, 2U);
    EXPECT_FALSE(parsed.truncated);
}

TEST(BatchParserTest, ParsesEf2FieldsAndCountsInvalidClosedBlock) {
    const auto parsed = rdm::ParseBatchText("<\r\n"
                                            "https://example.test/file\r\n"
                                            "Referer:  https://example.test/index  \r\n"
                                            "COOKIE: sample=value\r\n"
                                            "Filename: custom.zip\r\n"
                                            ">\r\n"
                                            "<\nfilename: missing-url.zip\n>\n");
    ASSERT_EQ(parsed.entries.size(), 1U);
    EXPECT_EQ(parsed.entries[0].url, "https://example.test/file");
    EXPECT_EQ(parsed.entries[0].referer, "https://example.test/index");
    EXPECT_EQ(parsed.entries[0].cookies, "sample=value");
    EXPECT_EQ(parsed.entries[0].filename, "custom.zip");
    EXPECT_EQ(parsed.invalid_lines, 1U);
    EXPECT_FALSE(parsed.truncated);
}

TEST(BatchParserTest, MarksTruncatedOnlyWhenWildcardExceedsLimit) {
    constexpr std::string_view text = "https://example.test/file[1-3]";
    const auto capped = rdm::ParseBatchText(text, 2);
    ASSERT_EQ(capped.entries.size(), 2U);
    EXPECT_EQ(capped.entries[0].url, "https://example.test/file1");
    EXPECT_EQ(capped.entries[1].url, "https://example.test/file2");
    EXPECT_TRUE(capped.truncated);
    const auto exact = rdm::ParseBatchText(text, 3);
    EXPECT_EQ(exact.entries.size(), 3U);
    EXPECT_FALSE(exact.truncated);
}

TEST(BatchParserTest, ExportsPlainUrlsWithCrLfAndParsesThemBack) {
    std::array<rdm::DownloadRecord, 3> records{};
    records[0].url = "https://example.test/a";
    records[0].filename = "a.zip";
    records[2].url = "http://example.test/b";

    const auto text = rdm::ExportUrlsTxt(records);
    EXPECT_EQ(text, "https://example.test/a\r\nhttp://example.test/b\r\n");
    const auto parsed = rdm::ParseBatchText(text);
    ASSERT_EQ(parsed.entries.size(), 2U);
    EXPECT_EQ(parsed.entries[0].url, records[0].url);
    EXPECT_TRUE(parsed.entries[0].filename.empty());
    EXPECT_EQ(parsed.entries[1].url, records[2].url);
    EXPECT_EQ(parsed.invalid_lines, 0U);
}

TEST(BatchParserTest, ExportsEf2WithCrLfAndPreservesMetadataOnRoundTrip) {
    std::array<rdm::DownloadRecord, 3> records{};
    records[0].url = "https://example.test/a";
    records[0].filename = "a.zip";
    records[0].referer = "https://example.test/index";
    records[0].cookies = "sample=value";
    records[2].url = "http://example.test/b";

    const auto text = rdm::ExportUrlsEf2(records);
    EXPECT_EQ(text, "<\r\nhttps://example.test/a\r\nreferer: https://example.test/index\r\n"
                    "cookie: sample=value\r\nfilename: a.zip\r\n>\r\n"
                    "<\r\nhttp://example.test/b\r\n>\r\n");
    const auto parsed = rdm::ParseBatchText(text);
    ASSERT_EQ(parsed.entries.size(), 2U);
    EXPECT_EQ(parsed.entries[0].url, records[0].url);
    EXPECT_EQ(parsed.entries[0].referer, records[0].referer);
    EXPECT_EQ(parsed.entries[0].cookies, records[0].cookies);
    EXPECT_EQ(parsed.entries[0].filename, records[0].filename);
    EXPECT_EQ(parsed.entries[1].url, records[2].url);
    EXPECT_TRUE(parsed.entries[1].referer.empty());
    EXPECT_TRUE(parsed.entries[1].cookies.empty());
    EXPECT_TRUE(parsed.entries[1].filename.empty());
    EXPECT_EQ(parsed.invalid_lines, 0U);
}

} // namespace
