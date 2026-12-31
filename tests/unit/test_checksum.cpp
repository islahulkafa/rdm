#include "engine/checksum.hpp"

#include <gtest/gtest.h>

#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

namespace rdm {
namespace {

class ChecksumTest : public testing::Test {
protected:
    void SetUp() override {
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        directory_ =
            std::filesystem::temp_directory_path() / ("rdm-checksum-" + std::to_string(stamp));
        ASSERT_TRUE(std::filesystem::create_directory(directory_));
        path_ = directory_ / "file.dat";
        std::ofstream file(path_, std::ios::binary);
        file << "abc";
        ASSERT_TRUE(file.good());
    }

    void TearDown() override {
        std::error_code ignored;
        std::filesystem::remove_all(directory_, ignored);
    }

    std::filesystem::path directory_;
    std::filesystem::path path_;
};

TEST_F(ChecksumTest, MatchesKnownFileDigests) {
    struct Example {
        HashAlgorithm algorithm;
        std::string_view expected;
    };
    constexpr std::array<Example, 3> examples{{
        {HashAlgorithm::Md5, "900150983cd24fb0d6963f7d28e17f72"},
        {HashAlgorithm::Sha1, "a9993e364706816aba3e25717850c26c9cd0d89d"},
        {HashAlgorithm::Sha256, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"},
    }};
    for (const auto& [algorithm, expected] : examples) {
        const auto actual = ComputeFileHashHex(path_, algorithm);
        ASSERT_TRUE(actual.has_value());
        EXPECT_EQ(*actual, expected);
    }
}

TEST_F(ChecksumTest, ParsesPastedChecksumAndCanonicalizesCase) {
    const auto parsed =
        ParseChecksumSpec(" \tShA-1 : A9993E364706816ABA3E25717850C26C9CD0D89D\r\n");
    ASSERT_TRUE(parsed.has_value());
    EXPECT_EQ(parsed->algorithm, HashAlgorithm::Sha1);
    EXPECT_EQ(parsed->expected_hex, "a9993e364706816aba3e25717850c26c9cd0d89d");
}

TEST_F(ChecksumTest, RejectsUnsupportedAlgorithmsAndMalformedDigests) {
    EXPECT_FALSE(ParseHashAlgorithm("sha512").has_value());
    EXPECT_FALSE(ParseChecksumSpec("900150983cd24fb0d6963f7d28e17f72").has_value());
    EXPECT_FALSE(ParseChecksumSpec("sha256:900150983cd24fb0d6963f7d28e17f72").has_value());
    EXPECT_FALSE(IsValidHexDigest("900150983cd24fb0d6963f7d28e17f7z", HashAlgorithm::Md5));
    EXPECT_TRUE(IsValidHexDigest("900150983CD24FB0D6963F7D28E17F72", HashAlgorithm::Md5));
}

TEST_F(ChecksumTest, VerifiesMatchesAndReportsMismatches) {
    EXPECT_TRUE(VerifyFileChecksum(path_, "MD5:900150983CD24FB0D6963F7D28E17F72").has_value());
    const auto mismatch = VerifyFileChecksum(path_, "md5:00000000000000000000000000000000");
    ASSERT_FALSE(mismatch.has_value());
    EXPECT_EQ(mismatch.error().code, ErrorCode::HashMismatch);
}

TEST_F(ChecksumTest, CancelsAfterReportingPartialProgress) {
    constexpr std::uint64_t file_size = 600000;
    {
        std::ofstream file(path_, std::ios::binary);
        file << std::string(file_size, 'a');
        ASSERT_TRUE(file.good());
    }
    std::atomic<bool> cancel{false};
    std::uint64_t reported = 0;
    const auto result = ComputeFileHashHex(path_, HashAlgorithm::Sha256, &cancel,
                                           [&](std::uint64_t read, std::uint64_t total) {
                                               EXPECT_EQ(total, file_size);
                                               if (read > 0) {
                                                   reported = read;
                                                   cancel.store(true);
                                               }
                                           });
    ASSERT_FALSE(result.has_value());
    EXPECT_EQ(result.error().code, ErrorCode::Cancelled);
    EXPECT_GT(reported, 0U);
    EXPECT_LT(reported, file_size);
}

} // namespace
} // namespace rdm
