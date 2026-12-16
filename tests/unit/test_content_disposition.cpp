#include <gtest/gtest.h>

#include "http/content_disposition.hpp"

TEST(ContentDispositionTest, ParsesQuotedAndRfc5987Filenames) {
    auto r1 = rdm::ParseContentDisposition(R"(attachment; filename="ubuntu-24.04.iso")");
    ASSERT_TRUE(r1.has_value());
    EXPECT_EQ(*r1, "ubuntu-24.04.iso");

    auto r2 = rdm::ParseContentDisposition(
        "attachment; filename=\"fallback.bin\"; filename*=UTF-8''%E2%82%AC%20rates.csv");
    ASSERT_TRUE(r2.has_value());
    EXPECT_EQ(*r2, "\xE2\x82\xAC rates.csv");
}

TEST(ContentDispositionTest, StripsPathTraversalFromFilename) {
    auto r = rdm::ParseContentDisposition(R"(attachment; filename="../../etc/passwd")");
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(*r, "passwd");
}
