#include <gtest/gtest.h>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <sddl.h>
#include <aclapi.h>

#include <array>
#include <atomic>
#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include "base/utf.hpp"
#include "os/pipe.hpp"

TEST(PipeIpcTest, RejectsInvalidAndOversizeFramesAndCommands) {
    const std::array<std::uint8_t, 4> zero_hdr{0, 0, 0, 0};
    EXPECT_FALSE(rdm::DecodeLengthPrefixedLength(zero_hdr).has_value());

    const std::array<std::uint8_t, 4> huge_hdr{0x01, 0x00, 0x20, 0x00}; // > 1 MiB
    EXPECT_FALSE(rdm::DecodeLengthPrefixedLength(huge_hdr).has_value());

    const std::string big(2U * 1024U * 1024U, 'a');
    EXPECT_FALSE(rdm::EncodeLengthPrefixedFrame(big).has_value());

    EXPECT_FALSE(rdm::DecodePipeCommandJson("{not json").has_value());
    EXPECT_FALSE(rdm::DecodePipeCommandJson(R"({"cmd":"unknown"})").has_value());
    EXPECT_FALSE(rdm::DecodePipeCommandJson(R"({"cmd":"add"})").has_value());
    EXPECT_FALSE(rdm::DecodePipeCommandJson(R"({"cmd":"add","url":"ftp://bad"})").has_value());

    EXPECT_FALSE(rdm::DecodePipeCommandJson(
        R"({"cmd":"add","url":"https://example.com","user_agent":"bad\r\nX: injected"})"));
    const auto browser = rdm::DecodePipeCommandJson(
        R"({"cmd":"add","url":"https://example.com","user_agent":"Browser/1"})");
    ASSERT_TRUE(browser);
    EXPECT_NE(rdm::EncodePipeCommandJson(*browser).find("Browser/1"), std::string::npos);

    rdm::PipeCommand add_cmd;
    add_cmd.kind = rdm::PipeCommand::Kind::Add;
    add_cmd.url = "https://example.com/file.zip";
    add_cmd.filename = "file.zip";
    add_cmd.referer = "https://example.com/";
    add_cmd.auto_start = false;

    const std::string encoded = rdm::EncodePipeCommandJson(add_cmd);
    const auto decoded = rdm::DecodePipeCommandJson(encoded);
    ASSERT_TRUE(decoded.has_value());
    EXPECT_EQ(decoded->kind, rdm::PipeCommand::Kind::Add);
    EXPECT_EQ(decoded->url, add_cmd.url);
    EXPECT_EQ(decoded->filename, add_cmd.filename);
    EXPECT_EQ(decoded->referer, add_cmd.referer);
    EXPECT_FALSE(decoded->auto_start);
    EXPECT_FALSE(decoded->browser_capture);
    EXPECT_TRUE(decoded->user_agent.empty());

    rdm::PipeCommand ping_cmd;
    ping_cmd.kind = rdm::PipeCommand::Kind::Ping;
    const auto ping_dec = rdm::DecodePipeCommandJson(rdm::EncodePipeCommandJson(ping_cmd));
    ASSERT_TRUE(ping_dec.has_value());
    EXPECT_EQ(ping_dec->kind, rdm::PipeCommand::Kind::Ping);

    EXPECT_FALSE(rdm::DecodePipeCommandJson(R"({"cmd":"batch"})").has_value());
    rdm::PipeCommand batch_cmd;
    batch_cmd.kind = rdm::PipeCommand::Kind::Batch;
    batch_cmd.batch_text = "https://example.com/a.zip\nhttps://example.com/b.zip";
    const auto batch_dec = rdm::DecodePipeCommandJson(rdm::EncodePipeCommandJson(batch_cmd));
    ASSERT_TRUE(batch_dec.has_value());
    EXPECT_EQ(batch_dec->kind, rdm::PipeCommand::Kind::Batch);
    EXPECT_EQ(batch_dec->batch_text, batch_cmd.batch_text);
}

TEST(PipeIpcTest, RoundTripsCommandsOverUserRestrictedNamedPipe) {
    const auto sid_res = rdm::CurrentUserSidString();
    ASSERT_TRUE(sid_res.has_value()) << sid_res.error().message;
    const std::wstring sddl = rdm::BuildUserRestrictedPipeSddl(*sid_res);
    EXPECT_NE(sddl.find(L"D:P(A;;GA;;;S-1-"), std::wstring::npos);

    const std::wstring pipe_name =
        L"\\\\.\\pipe\\rdm-test-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());

    std::atomic<int> received{0};
    rdm::PipeCommand last_cmd;
    rdm::PipeServer server;
    ASSERT_TRUE(server.Start(pipe_name, [&](rdm::PipeCommand cmd) {
        last_cmd = std::move(cmd);
        received.fetch_add(1, std::memory_order_release);
    }).has_value());

    // Verify ACL on the pipe rejects everyone except current user SID
    HANDLE probe = CreateFileW(pipe_name.c_str(), READ_CONTROL, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (probe != INVALID_HANDLE_VALUE) {
        PACL dacl = nullptr;
        PSECURITY_DESCRIPTOR sd = nullptr;
        ASSERT_EQ(GetSecurityInfo(probe, SE_KERNEL_OBJECT, DACL_SECURITY_INFORMATION, nullptr,
                                  nullptr, &dacl, nullptr, &sd),
                  ERROR_SUCCESS);
        ASSERT_NE(dacl, nullptr);
        ACL_SIZE_INFORMATION acl_info{};
        ASSERT_TRUE(GetAclInformation(dacl, &acl_info, sizeof(acl_info), AclSizeInformation));
        EXPECT_EQ(acl_info.AceCount, 1U);
        LPVOID ace_ptr = nullptr;
        ASSERT_TRUE(GetAce(dacl, 0, &ace_ptr));
        auto* ace = static_cast<ACCESS_ALLOWED_ACE*>(ace_ptr);
        LPWSTR sid_wstr = nullptr;
        ASSERT_TRUE(ConvertSidToStringSidW(reinterpret_cast<PSID>(&ace->SidStart), &sid_wstr));
        const auto ace_sid = rdm::WideToUtf8(sid_wstr);
        LocalFree(sid_wstr);
        LocalFree(sd);
        CloseHandle(probe);
        ASSERT_TRUE(ace_sid.has_value());
        EXPECT_EQ(*ace_sid, *sid_res);
    }

    rdm::PipeCommand cmd;
    cmd.kind = rdm::PipeCommand::Kind::Add;
    cmd.url = "https://example.com/archive.tar.gz";
    cmd.filename = "archive.tar.gz";

    const auto send_res = rdm::PipeClient::Send(pipe_name, cmd, 2000);
    ASSERT_TRUE(send_res.has_value()) << send_res.error().message;
    EXPECT_EQ(received.load(std::memory_order_acquire), 1);
    EXPECT_EQ(last_cmd.kind, rdm::PipeCommand::Kind::Add);
    EXPECT_EQ(last_cmd.url, "https://example.com/archive.tar.gz");
    EXPECT_EQ(last_cmd.filename, "archive.tar.gz");

    rdm::PipeCommand show_cmd;
    show_cmd.kind = rdm::PipeCommand::Kind::Show;
    ASSERT_TRUE(rdm::PipeClient::Send(pipe_name, show_cmd, 2000).has_value());
    EXPECT_EQ(received.load(std::memory_order_acquire), 2);
    EXPECT_EQ(last_cmd.kind, rdm::PipeCommand::Kind::Show);

    server.Stop();
}

TEST(PipeIpcTest, EnforcesSingleInstanceMutex) {
    const std::wstring name =
        L"Local\\RdmMutexTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
        std::to_wstring(std::chrono::steady_clock::now().time_since_epoch().count());

    rdm::SingleInstanceMutex m1;
    rdm::SingleInstanceMutex m2;
    const auto r1 = m1.Acquire(name);
    ASSERT_TRUE(r1.has_value());
    EXPECT_TRUE(*r1);

    const auto r2 = m2.Acquire(name);
    ASSERT_TRUE(r2.has_value());
    EXPECT_FALSE(*r2);

    m1.Release();
    const auto r3 = m2.Acquire(name);
    ASSERT_TRUE(r3.has_value());
    EXPECT_TRUE(*r3);
}
