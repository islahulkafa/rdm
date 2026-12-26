#include <array>
#include <chrono>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include <gtest/gtest.h>

#include "base/log.hpp"

namespace rdm {
namespace {

TEST(LogRedactionTest, SinkAndRecentOnlyReceiveRedactedEntries) {
    Logger logger;
    std::string delivered;
    logger.SetSink([&](const LogEntry& entry) {
        delivered = entry.message;
        EXPECT_EQ(logger.Recent().size(), 1U);
    });

    logger.Log(LogLevel::Warn, "network", "Authorization: Bearer example-secret");

    const auto recent = logger.Recent();
    ASSERT_EQ(recent.size(), 1U);
    EXPECT_EQ(recent.front().message, "Authorization: <redacted>");
    EXPECT_EQ(delivered, "Authorization: <redacted>");
}

TEST(LogRedactionTest, BestEffortLogContainsSinkFailure) {
    auto& logger = GlobalLogger();
    bool delivered = false;
    logger.SetSink([&](const LogEntry& entry) {
        delivered = true;
        EXPECT_EQ(entry.message, "Status code=403");
        throw std::runtime_error("sink failed");
    });

    EXPECT_NO_THROW(TryLog(LogLevel::Error, "download", "Status code={}", 403));
    logger.SetSink({});
    EXPECT_TRUE(delivered);
}

TEST(LogRedactionTest, LogEntriesCannotIntroduceNewLines) {
    Logger logger;
    logger.Log(LogLevel::Info, "engine\r\ncategory", "starting\r\nnext\x1b[31m");

    const auto recent = logger.Recent();
    ASSERT_EQ(recent.size(), 1U);
    EXPECT_EQ(recent.front().category.find_first_of("\r\n"), std::string::npos);
    EXPECT_EQ(recent.front().message.find_first_of("\r\n\x1b"), std::string::npos);
}

TEST(LogRedactionTest, RedactsSensitiveFormsAndKeepsSafeContext) {
    const std::array inputs{
        std::pair{"received cOoKiE: session=example-secret", "received cOoKiE: <redacted>"},
        std::pair{"Set-Cookie: session=example-secret\r\n example-secret",
                  "Set-Cookie: <redacted>"},
        std::pair{"proxy-authorization:\tBasic example-secret", "proxy-authorization: <redacted>"},
        std::pair{"connect https://example-user:example-secret@host:8443/file HTTP 404",
                  "connect https://<redacted>@host:8443/file HTTP 404"},
        std::pair{"https://host/file?token=example-secret&name=keep&SIG=example-secret#section",
                  "https://host/file?token=<redacted>&name=keep&SIG=<redacted>#section"},
        std::pair{"https://host/?X-Amz-Signature=example-secret&%74oken=example-secret",
                  "https://host/?X-Amz-Signature=<redacted>&%74oken=<redacted>"},
        std::pair{"password=\"example secret\" HTTP 403", "password=<redacted> HTTP 403"},
        std::pair{"envelope dpapi:v1:ZXhhbXBsZQ== failed", "envelope dpapi:v1:<redacted> failed"},
        std::pair{"https://host/file?keyboard=keep&note=normal HTTP 404",
                  "https://host/file?keyboard=keep&note=normal HTTP 404"},
    };
    Logger logger(1U);
    for (const auto& [input, expected] : inputs) {
        SCOPED_TRACE(input);
        logger.Log(LogLevel::Info, "download", input);
        ASSERT_EQ(logger.Recent().front().message, expected);
    }
}

TEST(LogRedactionTest, TailPreservesNewestCompleteLinesWithinBudget) {
    const std::array entries{
        LogEntry{.timestamp = {}, .level = LogLevel::Info, .category = "engine", .message = "old"},
        LogEntry{.timestamp = {},
                 .level = LogLevel::Warn,
                 .category = "engine\r\n",
                 .message = "Cookie: session=example-secret\r\nforged"},
    };
    constexpr std::string_view newest =
        "1970-01-01 00:00:00 [WARN] [engine  ] Cookie: <redacted>\r\n";
    EXPECT_EQ(FormatRedactedLogTail(entries, newest.size()), newest);
    EXPECT_EQ(FormatRedactedLogTail(entries, newest.size() - 1), "");
    EXPECT_EQ(FormatRedactedLogTail(entries, 0), "");
}

TEST(LogRedactionTest, LoggerTailKeepsChronologyAfterRingWraps) {
    Logger logger(2U);
    logger.Log(LogLevel::Info, "engine", "first");
    logger.Log(LogLevel::Info, "engine", "second");
    logger.Log(LogLevel::Info, "engine", "third");

    const auto tail = logger.RedactedTail();
    EXPECT_EQ(tail.find("first"), std::string::npos);
    ASSERT_NE(tail.find("second"), std::string::npos);
    ASSERT_NE(tail.find("third"), std::string::npos);
    EXPECT_LT(tail.find("second"), tail.find("third"));
    EXPECT_EQ(logger.RedactedTail(), FormatRedactedLogTail(logger.Recent()));
}

} // namespace
} // namespace rdm
