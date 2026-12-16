#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>
#include <string_view>

#include "http/chunked.hpp"

TEST(ChunkedDecoderTest, DecodesChunksWithExtensionsTrailersAndArbitrarySplits) {
    const std::string_view wire =
        "5;ext=1\r\nHello\r\n"
        "6\r\n World\r\n"
        "0\r\nX-Trailer: yes\r\n\r\n";

    for (std::size_t step : {std::size_t{1}, std::size_t{2}, std::size_t{5}, wire.size()}) {
        rdm::ChunkedDecoder decoder;
        std::string output;
        std::size_t offset = 0;
        bool done = false;
        while (offset < wire.size() && !done) {
            const std::size_t n = std::min(step, wire.size() - offset);
            const auto slice = std::as_bytes(std::span{wire.data() + offset, n});
            auto res = decoder.Feed(slice, [&](std::span<const std::byte> chunk) {
                output.append(reinterpret_cast<const char*>(chunk.data()), chunk.size());
            });
            ASSERT_TRUE(res.has_value()) << res.error().ToString();
            offset += res->consumed;
            done = res->finished;
        }
        EXPECT_TRUE(done);
        EXPECT_EQ(offset, wire.size());
        EXPECT_EQ(output, "Hello World");
    }
}

TEST(ChunkedDecoderTest, RejectsInvalidChunkSyntax) {
    rdm::ChunkedDecoder decoder;
    const std::string_view bad = "ZZ\r\n";
    auto res = decoder.Feed(std::as_bytes(std::span{bad.data(), bad.size()}),
                            [](std::span<const std::byte>) {});
    EXPECT_FALSE(res.has_value());
}
