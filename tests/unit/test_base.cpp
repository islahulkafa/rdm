#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "base/crc32.hpp"
#include "base/log.hpp"
#include "base/result.hpp"
#include "base/ring_buffer.hpp"
#include "base/utf.hpp"

TEST(ResultTest, MakeErrorCapturesCodeMessageAndLocation) {
    auto err_res = []() -> rdm::Result<int> {
        return rdm::MakeError(rdm::ErrorCode::DiskFull, "no space left", 112);
    }();
    ASSERT_FALSE(err_res.has_value());
    EXPECT_EQ(err_res.error().code, rdm::ErrorCode::DiskFull);
    EXPECT_EQ(err_res.error().detail_code, 112);
    EXPECT_EQ(err_res.error().message, "no space left");
    EXPECT_NE(err_res.error().ToString().find("no space left"), std::string::npos);
}

TEST(Crc32Test, MatchesStandardIeeeVector) {
    const std::string_view input = "123456789";
    const auto bytes = std::as_bytes(std::span{input.data(), input.size()});
    EXPECT_EQ(rdm::ComputeCrc32(bytes), 0xCBF43926U);

    // Incremental update must match single-pass.
    std::uint32_t crc = 0;
    crc = rdm::UpdateCrc32(crc, bytes.subspan(0, 4));
    crc = rdm::UpdateCrc32(crc, bytes.subspan(4));
    EXPECT_EQ(crc, 0xCBF43926U);
}

TEST(UtfTest, RoundTripsAsciiAndUnicodeAndRejectsInvalidUtf8) {
    const std::string utf8 = "Rapid-\xE3\x83\x80\xE3\x82\xA6\xE3\x83\xB3\xE3\x83\xAD\xE3\x83\xBC\xE3\x83\x89.bin";
    auto wide = rdm::Utf8ToWide(utf8);
    ASSERT_TRUE(wide.has_value());
    auto back = rdm::WideToUtf8(*wide);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(*back, utf8);

    const std::string invalid = "\xFF\xFE";
    auto bad = rdm::Utf8ToWide(invalid);
    EXPECT_FALSE(bad.has_value());
}

TEST(RingBufferTest, OverwritesOldestEntriesWhenFull) {
    rdm::RingBuffer<int> rb(3);
    EXPECT_TRUE(rb.Empty());
    rb.Push(1);
    rb.Push(2);
    rb.Push(3);
    EXPECT_EQ(rb.Size(), 3U);
    rb.Push(4);
    EXPECT_EQ(rb.Size(), 3U);
    auto items = rb.Snapshot();
    ASSERT_EQ(items.size(), 3U);
    EXPECT_EQ(items[0], 2);
    EXPECT_EQ(items[1], 3);
    EXPECT_EQ(items[2], 4);
}

TEST(LogTest, RecordsAndCapsEntries) {
    rdm::Logger logger(4);
    for (int i = 0; i < 6; ++i) {
        logger.Log(rdm::LogLevel::Info, "net", std::to_string(i));
    }
    auto entries = logger.Recent();
    ASSERT_EQ(entries.size(), 4U);
    EXPECT_EQ(entries.front().message, "2");
    EXPECT_EQ(entries.back().message, "5");
}
