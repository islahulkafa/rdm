#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <atomic>
#include <chrono>
#include <sstream>
#include <string>

#include "base/json.hpp"
#include "host/native_messaging.hpp"

TEST(NativeMessagingTest, RejectsInvalidLengthsAndPayloads) {
    std::istringstream empty("");
    EXPECT_FALSE(rdm::ReadNativeMessage(empty).has_value());

    std::string zero_len(4, '\0');
    std::istringstream zstream(zero_len);
    EXPECT_FALSE(rdm::ReadNativeMessage(zstream).has_value());

    std::string huge_len("\x01\x00\x20\x00", 4);
    std::istringstream hstream(huge_len);
    EXPECT_FALSE(rdm::ReadNativeMessage(hstream).has_value());

    std::string truncated("\x10\x00\x00\x00" "abc", 7);
    std::istringstream tstream(truncated);
    EXPECT_FALSE(rdm::ReadNativeMessage(tstream).has_value());

    EXPECT_FALSE(rdm::ParseNativeHostRequest("{bad").has_value());
    EXPECT_FALSE(rdm::ParseNativeHostRequest(R"({"url":"ftp://example.com/a"})").has_value());
    EXPECT_FALSE(rdm::ParseNativeHostRequest(R"({})").has_value());
    EXPECT_FALSE(rdm::ParseNativeHostRequest(
        R"({"url":"https://example.com","user_agent":"bad\nX: injected"})"));
}

TEST(NativeMessagingTest, BuildsValidChromeAndFirefoxManifests) {
    const auto chrome_json = rdm::BuildChromeNativeHostManifest(
        R"(C:\Program Files\RDM\rdm_host.exe)", "abcdefghijklmnopqrstuvwxyzabcdef");
    const auto chrome_parsed = rdm::JsonValue::Parse(chrome_json);
    ASSERT_TRUE(chrome_parsed.has_value());
    EXPECT_EQ(chrome_parsed->Find("name")->AsString(), "com.rdm.host");
    EXPECT_EQ(chrome_parsed->Find("type")->AsString(), "stdio");
    ASSERT_NE(chrome_parsed->Find("allowed_origins"), nullptr);

    const auto ff_json = rdm::BuildFirefoxNativeHostManifest(
        R"(C:\Program Files\RDM\rdm_host.exe)", "rdm@rapid-download-manager.local");
    const auto ff_parsed = rdm::JsonValue::Parse(ff_json);
    ASSERT_TRUE(ff_parsed.has_value());
    EXPECT_EQ(ff_parsed->Find("name")->AsString(), "com.rdm.host");
    ASSERT_NE(ff_parsed->Find("allowed_extensions"), nullptr);
}

TEST(NativeMessagingTest, BridgesNativeMessageStreamToNamedPipeServer) {
    const std::wstring pipe_name =
        L"\\\\.\\pipe\\rdm-nm-test-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());

    std::atomic<int> count{0};
    rdm::PipeCommand got;
    rdm::PipeServer server;
    ASSERT_TRUE(server.Start(pipe_name, [&](rdm::PipeCommand cmd) {
        got = std::move(cmd);
        count.fetch_add(1, std::memory_order_release);
    }).has_value());

    std::stringstream req_buf;
    ASSERT_TRUE(rdm::WriteNativeMessage(
                    req_buf,
                    R"({"url":"https://cdn.example.com/setup.exe","filename":"setup.exe","referer":"https://example.com/dl","cookies":"sid=abc","user_agent":"Browser/1"})")
                    .has_value());

    std::stringstream resp_buf;
    EXPECT_TRUE(rdm::ProcessNativeMessageOnce(req_buf, resp_buf, pipe_name));
    EXPECT_FALSE(rdm::ProcessNativeMessageOnce(req_buf, resp_buf, pipe_name)); // Clean EOF

    EXPECT_EQ(count.load(std::memory_order_acquire), 1);
    EXPECT_EQ(got.kind, rdm::PipeCommand::Kind::Add);
    EXPECT_EQ(got.url, "https://cdn.example.com/setup.exe");
    EXPECT_EQ(got.filename, "setup.exe");
    EXPECT_EQ(got.referer, "https://example.com/dl");
    EXPECT_EQ(got.cookies, "sid=abc");
    EXPECT_EQ(got.user_agent, "Browser/1");
    EXPECT_TRUE(got.browser_capture);

    const auto reply = rdm::ReadNativeMessage(resp_buf);
    ASSERT_TRUE(reply.has_value());
    const auto parsed = rdm::JsonValue::Parse(*reply);
    ASSERT_TRUE(parsed.has_value());
    EXPECT_TRUE(parsed->Find("ok")->AsBool(false));

    // Ping with running server -> app_running = true; batch -> delivers PipeCommand::Kind::Batch
    std::stringstream ping_req;
    ASSERT_TRUE(rdm::WriteNativeMessage(ping_req, R"({"action":"ping"})").has_value());
    std::stringstream ping_resp;
    EXPECT_TRUE(rdm::ProcessNativeMessageOnce(ping_req, ping_resp, pipe_name));
    const auto ping_reply = rdm::ReadNativeMessage(ping_resp);
    ASSERT_TRUE(ping_reply.has_value());
    const auto ping_json = rdm::JsonValue::Parse(*ping_reply);
    ASSERT_TRUE(ping_json.has_value());
    EXPECT_TRUE(ping_json->Find("ok")->AsBool(false));
    EXPECT_TRUE(ping_json->Find("app_running")->AsBool(false));

    std::stringstream batch_req;
    ASSERT_TRUE(rdm::WriteNativeMessage(
                    batch_req,
                    R"({"action":"batch","batch_text":"https://example.com/a.zip\nhttps://example.com/b.zip"})")
                    .has_value());
    std::stringstream batch_resp;
    EXPECT_TRUE(rdm::ProcessNativeMessageOnce(batch_req, batch_resp, pipe_name));
    EXPECT_EQ(got.kind, rdm::PipeCommand::Kind::Batch);
    EXPECT_EQ(got.batch_text, "https://example.com/a.zip\nhttps://example.com/b.zip");

    server.Stop();

    // Ping when no server is listening -> app_running = false without launching rdm.exe
    std::stringstream closed_req;
    ASSERT_TRUE(rdm::WriteNativeMessage(closed_req, R"({"action":"ping"})").has_value());
    std::stringstream closed_resp;
    EXPECT_TRUE(rdm::ProcessNativeMessageOnce(closed_req, closed_resp, pipe_name));
    const auto closed_reply = rdm::ReadNativeMessage(closed_resp);
    ASSERT_TRUE(closed_reply.has_value());
    const auto closed_json = rdm::JsonValue::Parse(*closed_reply);
    ASSERT_TRUE(closed_json.has_value());
    EXPECT_TRUE(closed_json->Find("ok")->AsBool(false));
    EXPECT_FALSE(closed_json->Find("app_running")->AsBool(true));
}
