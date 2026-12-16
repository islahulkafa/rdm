#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string_view>

#include "http/response_parser.hpp"

TEST(ResponseParserTest, ParsesSplitAtEverySingleByteBoundary) {
    const std::string_view raw =
        "HTTP/1.1 206 Partial Content\r\n"
        "Content-Type: application/octet-stream\r\n"
        "Content-Range: bytes 1024-2047/4096\r\n"
        "Content-Length: 1024\r\n"
        "ETag: \"abc-123\"\r\n"
        "\r\nBODYDATA";

    for (std::size_t split = 1; split < raw.size(); ++split) {
        rdm::HttpResponseParser parser;
        const auto bytes = std::as_bytes(std::span{raw.data(), raw.size()});
        auto r1 = parser.Feed(bytes.subspan(0, split));
        ASSERT_TRUE(r1.has_value()) << "split=" << split << " err=" << r1.error().ToString();
        std::size_t body_offset = split;
        if (r1->state == rdm::HttpResponseParser::State::NeedMore) {
            auto r2 = parser.Feed(bytes.subspan(split));
            ASSERT_TRUE(r2.has_value()) << "split=" << split << " err=" << r2.error().ToString();
            ASSERT_EQ(r2->state, rdm::HttpResponseParser::State::HeadersComplete);
            body_offset = split + r2->consumed;
        } else {
            ASSERT_EQ(r1->state, rdm::HttpResponseParser::State::HeadersComplete);
            body_offset = r1->consumed;
        }
        EXPECT_EQ(raw.substr(body_offset), "BODYDATA");
        const auto& head = parser.Head();
        EXPECT_EQ(head.status_code, 206);
        EXPECT_EQ(head.content_length, 1024U);
        ASSERT_TRUE(head.content_range.has_value());
        EXPECT_EQ(head.content_range->begin, 1024U);
        EXPECT_EQ(head.content_range->end, 2048U);
        EXPECT_EQ(head.content_range->total, 4096U);
        EXPECT_EQ(head.Header("etag"), "\"abc-123\"");
    }
}

TEST(ResponseParserTest, RejectsConflictingLengthsAndOversizeHeaders) {
    {
        rdm::HttpResponseParser parser;
        const std::string_view raw =
            "HTTP/1.1 200 OK\r\nContent-Length: 10\r\nTransfer-Encoding: chunked\r\n\r\n";
        auto res = parser.Feed(std::as_bytes(std::span{raw.data(), raw.size()}));
        EXPECT_FALSE(res.has_value());
    }
    {
        rdm::HttpResponseParser parser;
        const std::string_view raw =
            "HTTP/1.1 200 OK\r\nContent-Length: 10\r\nContent-Length: 20\r\n\r\n";
        auto res = parser.Feed(std::as_bytes(std::span{raw.data(), raw.size()}));
        EXPECT_FALSE(res.has_value());
    }
    {
        rdm::HttpResponseParser parser;
        std::string big = "HTTP/1.1 200 OK\r\nX-Big: ";
        big.append(70000, 'a');
        big.append("\r\n\r\n");
        auto res = parser.Feed(std::as_bytes(std::span{big.data(), big.size()}));
        EXPECT_FALSE(res.has_value());
    }
}
