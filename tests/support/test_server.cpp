#include "support/test_server.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef SECURITY_WIN32
#define SECURITY_WIN32
#endif
#ifndef SCHANNEL_USE_BLACKLISTS
#define SCHANNEL_USE_BLACKLISTS
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <wincrypt.h>
#include <ncrypt.h>
#include <subauth.h>
#include <schannel.h>
#include <security.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <format>
#include <thread>

#include "base/utf.hpp"
#include "http/auth.hpp"
#include "http/response_parser.hpp"
#include "os/hash_cng.hpp"

namespace rdm::testing {

namespace {

std::string ToLowerAscii(std::string_view s) {
    std::string out;
    out.reserve(s.size());
    for (const char c : s) {
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return out;
}

std::string_view TrimOws(std::string_view s) noexcept {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t')) {
        s.remove_prefix(1);
    }
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t')) {
        s.remove_suffix(1);
    }
    return s;
}

struct ParsedRequest {
    std::string method;
    std::string path;
    std::map<std::string, std::string, CaseInsensitiveLess> headers;
};

bool ParseHttpRequestHead(std::string_view head, ParsedRequest& out) {
    const std::size_t crlf = head.find("\r\n");
    const std::string_view req_line = crlf == std::string_view::npos ? head : head.substr(0, crlf);
    const std::size_t sp1 = req_line.find(' ');
    if (sp1 == std::string_view::npos) {
        return false;
    }
    const std::size_t sp2 = req_line.find(' ', sp1 + 1);
    if (sp2 == std::string_view::npos) {
        return false;
    }
    out.method = std::string(req_line.substr(0, sp1));
    std::string_view target = req_line.substr(sp1 + 1, sp2 - sp1 - 1);
    const std::size_t q = target.find('?');
    out.path = std::string(q == std::string_view::npos ? target : target.substr(0, q));
    if (out.path.empty()) {
        out.path = "/";
    }

    if (crlf != std::string_view::npos) {
        std::size_t pos = crlf + 2;
        while (pos < head.size()) {
            const std::size_t next = head.find("\r\n", pos);
            const std::string_view line =
                next == std::string_view::npos ? head.substr(pos) : head.substr(pos, next - pos);
            pos = next == std::string_view::npos ? head.size() : next + 2;
            const std::size_t colon = line.find(':');
            if (colon != std::string_view::npos) {
                out.headers.insert_or_assign(std::string(TrimOws(line.substr(0, colon))),
                                             std::string(TrimOws(line.substr(colon + 1))));
            }
        }
    }
    return true;
}

bool ParseSingleRange(std::string_view range_hdr, std::uint64_t total_size, std::uint64_t& out_begin,
                      std::uint64_t& out_end) noexcept {
    if (range_hdr.rfind("bytes=", 0) != 0) {
        return false;
    }
    range_hdr.remove_prefix(6);
    const std::size_t comma = range_hdr.find(',');
    if (comma != std::string_view::npos) {
        range_hdr = range_hdr.substr(0, comma);
    }
    const std::size_t dash = range_hdr.find('-');
    if (dash == std::string_view::npos) {
        return false;
    }
    const std::string_view a = TrimOws(range_hdr.substr(0, dash));
    const std::string_view b = TrimOws(range_hdr.substr(dash + 1));
    if (a.empty() && b.empty()) {
        return false;
    }
    if (total_size == 0) {
        return false;
    }
    if (a.empty()) {
        std::uint64_t suffix = 0;
        const auto [p, ec] = std::from_chars(b.data(), b.data() + b.size(), suffix);
        if (ec != std::errc{} || p != b.data() + b.size() || suffix == 0) {
            return false;
        }
        out_begin = suffix >= total_size ? 0 : (total_size - suffix);
        out_end = total_size;
        return true;
    }
    std::uint64_t start = 0;
    const auto [p1, ec1] = std::from_chars(a.data(), a.data() + a.size(), start);
    if (ec1 != std::errc{} || p1 != a.data() + a.size() || start >= total_size) {
        return false;
    }
    if (b.empty()) {
        out_begin = start;
        out_end = total_size;
        return true;
    }
    std::uint64_t last = 0;
    const auto [p2, ec2] = std::from_chars(b.data(), b.data() + b.size(), last);
    if (ec2 != std::errc{} || p2 != b.data() + b.size() || last < start) {
        return false;
    }
    out_begin = start;
    out_end = std::min<std::uint64_t>(last + 1ULL, total_size);
    return true;
}

class SocketChannel {
public:
    virtual ~SocketChannel() = default;
    virtual int Recv(char* buf, int len) = 0;
    virtual bool SendAll(std::span<const std::byte> data) = 0;
};

class PlainChannel final : public SocketChannel {
public:
    explicit PlainChannel(SOCKET s) : sock_(s) {}

    int Recv(char* buf, int len) override { return recv(sock_, buf, len, 0); }

    bool SendAll(std::span<const std::byte> data) override {
        std::size_t off = 0;
        while (off < data.size()) {
            const int n = send(sock_, reinterpret_cast<const char*>(data.data() + off),
                               static_cast<int>(data.size() - off), 0);
            if (n <= 0) {
                return false;
            }
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

private:
    SOCKET sock_;
};

class TlsServerChannel final : public SocketChannel {
public:
    TlsServerChannel(SOCKET s, CredHandle* cred) : sock_(s), cred_(cred) {}

    ~TlsServerChannel() override {
        if (has_ctx_) {
            DeleteSecurityContext(&ctx_);
        }
    }

    bool Handshake() {
        std::vector<char> in_buf;
        char raw[16384];
        bool first = true;

        for (;;) {
            if (in_buf.empty() || !first) {
                const int n = recv(sock_, raw, sizeof(raw), 0);
                if (n <= 0) {
                    return false;
                }
                in_buf.insert(in_buf.end(), raw, raw + n);
            }

            SecBuffer in_sec[2]{};
            in_sec[0].pvBuffer = in_buf.data();
            in_sec[0].cbBuffer = static_cast<unsigned long>(in_buf.size());
            in_sec[0].BufferType = SECBUFFER_TOKEN;
            in_sec[1].BufferType = SECBUFFER_EMPTY;
            SecBufferDesc in_desc{SECBUFFER_VERSION, 2, in_sec};

            SecBuffer out_sec[1]{};
            out_sec[0].BufferType = SECBUFFER_TOKEN;
            SecBufferDesc out_desc{SECBUFFER_VERSION, 1, out_sec};

            DWORD ctx_attrs = 0;
            TimeStamp expiry{};
            const SECURITY_STATUS st = AcceptSecurityContext(
                cred_, first ? nullptr : &ctx_, &in_desc,
                ASC_REQ_SEQUENCE_DETECT | ASC_REQ_REPLAY_DETECT | ASC_REQ_CONFIDENTIALITY |
                    ASC_REQ_ALLOCATE_MEMORY | ASC_REQ_STREAM,
                0, &ctx_, &out_desc, &ctx_attrs, &expiry);
            first = false;
            has_ctx_ = true;

            if (out_sec[0].cbBuffer > 0 && out_sec[0].pvBuffer != nullptr) {
                const bool ok = SendRaw(
                    std::as_bytes(std::span{static_cast<const char*>(out_sec[0].pvBuffer),
                                            out_sec[0].cbBuffer}));
                FreeContextBuffer(out_sec[0].pvBuffer);
                if (!ok) {
                    return false;
                }
            }

            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                continue;
            }
            if (in_sec[1].BufferType == SECBUFFER_EXTRA && in_sec[1].cbBuffer > 0) {
                const std::size_t extra = in_sec[1].cbBuffer;
                const std::size_t used = in_buf.size() - extra;
                in_buf.erase(in_buf.begin(), in_buf.begin() + static_cast<std::ptrdiff_t>(used));
            } else {
                in_buf.clear();
            }

            if (st == SEC_E_OK) {
                QueryContextAttributesW(&ctx_, SECPKG_ATTR_STREAM_SIZES, &sizes_);
                if (!in_buf.empty()) {
                    pending_cipher_ = std::move(in_buf);
                }
                return true;
            }
            if (st != SEC_I_CONTINUE_NEEDED) {
                return false;
            }
        }
    }

    int Recv(char* buf, int len) override {
        if (!pending_plain_.empty()) {
            const int take = std::min<int>(len, static_cast<int>(pending_plain_.size()));
            std::memcpy(buf, pending_plain_.data(), static_cast<std::size_t>(take));
            pending_plain_.erase(pending_plain_.begin(), pending_plain_.begin() + take);
            return take;
        }
        char raw[16384];
        for (;;) {
            if (pending_cipher_.empty()) {
                const int n = recv(sock_, raw, sizeof(raw), 0);
                if (n <= 0) {
                    return n;
                }
                pending_cipher_.insert(pending_cipher_.end(), raw, raw + n);
            }
            SecBuffer bufs[4]{};
            bufs[0].pvBuffer = pending_cipher_.data();
            bufs[0].cbBuffer = static_cast<unsigned long>(pending_cipher_.size());
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[1].BufferType = SECBUFFER_EMPTY;
            bufs[2].BufferType = SECBUFFER_EMPTY;
            bufs[3].BufferType = SECBUFFER_EMPTY;
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

            const SECURITY_STATUS st = DecryptMessage(&ctx_, &desc, 0, nullptr);
            if (st == SEC_E_INCOMPLETE_MESSAGE) {
                const int n = recv(sock_, raw, sizeof(raw), 0);
                if (n <= 0) {
                    return -1;
                }
                pending_cipher_.insert(pending_cipher_.end(), raw, raw + n);
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) {
                return 0;
            }
            if (st != SEC_E_OK && st != SEC_I_RENEGOTIATE) {
                return -1;
            }
            std::vector<char> leftover;
            for (const auto& b : bufs) {
                if (b.BufferType == SECBUFFER_DATA && b.cbBuffer > 0) {
                    const auto* p = static_cast<const char*>(b.pvBuffer);
                    pending_plain_.insert(pending_plain_.end(), p, p + b.cbBuffer);
                } else if (b.BufferType == SECBUFFER_EXTRA && b.cbBuffer > 0) {
                    const auto* p = static_cast<const char*>(b.pvBuffer);
                    leftover.assign(p, p + b.cbBuffer);
                }
            }
            pending_cipher_ = std::move(leftover);
            if (!pending_plain_.empty()) {
                const int take = std::min<int>(len, static_cast<int>(pending_plain_.size()));
                std::memcpy(buf, pending_plain_.data(), static_cast<std::size_t>(take));
                pending_plain_.erase(pending_plain_.begin(), pending_plain_.begin() + take);
                return take;
            }
        }
    }

    bool SendAll(std::span<const std::byte> data) override {
        std::size_t off = 0;
        const std::size_t max_chunk = std::max<std::size_t>(sizes_.cbMaximumMessage, 1024);
        std::vector<char> frame;
        while (off < data.size()) {
            const std::size_t take = std::min(max_chunk, data.size() - off);
            frame.resize(sizes_.cbHeader + take + sizes_.cbTrailer);
            std::memcpy(frame.data() + sizes_.cbHeader, data.data() + off, take);

            SecBuffer bufs[4]{};
            bufs[0].pvBuffer = frame.data();
            bufs[0].cbBuffer = sizes_.cbHeader;
            bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
            bufs[1].pvBuffer = frame.data() + sizes_.cbHeader;
            bufs[1].cbBuffer = static_cast<unsigned long>(take);
            bufs[1].BufferType = SECBUFFER_DATA;
            bufs[2].pvBuffer = frame.data() + sizes_.cbHeader + take;
            bufs[2].cbBuffer = sizes_.cbTrailer;
            bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
            bufs[3].BufferType = SECBUFFER_EMPTY;
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

            if (EncryptMessage(&ctx_, 0, &desc, 0) != SEC_E_OK) {
                return false;
            }
            const std::size_t total =
                bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer;
            if (!SendRaw(std::as_bytes(std::span{frame.data(), total}))) {
                return false;
            }
            off += take;
        }
        return true;
    }

private:
    bool SendRaw(std::span<const std::byte> bytes) {
        std::size_t off = 0;
        while (off < bytes.size()) {
            const int n = send(sock_, reinterpret_cast<const char*>(bytes.data() + off),
                               static_cast<int>(bytes.size() - off), 0);
            if (n <= 0) {
                return false;
            }
            off += static_cast<std::size_t>(n);
        }
        return true;
    }

    SOCKET sock_;
    CredHandle* cred_;
    CtxtHandle ctx_{};
    bool has_ctx_{false};
    SecPkgContext_StreamSizes sizes_{};
    std::vector<char> pending_cipher_;
    std::vector<char> pending_plain_;
};

std::string StatusReason(int code) {
    switch (code) {
    case 200:
        return "OK";
    case 206:
        return "Partial Content";
    case 301:
        return "Moved Permanently";
    case 302:
        return "Found";
    case 307:
        return "Temporary Redirect";
    case 401:
        return "Unauthorized";
    case 403:
        return "Forbidden";
    case 404:
        return "Not Found";
    case 416:
        return "Range Not Satisfiable";
    case 429:
        return "Too Many Requests";
    case 503:
        return "Service Unavailable";
    default:
        return "Error";
    }
}

bool VerifyBasicAuth(std::string_view auth_hdr, std::string_view user, std::string_view pass) {
    return auth_hdr == BuildBasicAuthorization(user, pass);
}

bool VerifyDigestAuth(std::string_view auth_hdr, std::string_view method, std::string_view user,
                      std::string_view pass, std::string_view realm, std::string_view nonce) {
    if (auth_hdr.rfind("Digest ", 0) != 0) {
        return false;
    }
    auto find_param = [&](std::string_view key) -> std::string {
        const std::string needle = std::string(key) + "=";
        const std::size_t p = auth_hdr.find(needle);
        if (p == std::string_view::npos) {
            return {};
        }
        std::size_t v = p + needle.size();
        if (v < auth_hdr.size() && auth_hdr[v] == '"') {
            ++v;
            const std::size_t end = auth_hdr.find('"', v);
            return end == std::string_view::npos ? std::string{} : std::string(auth_hdr.substr(v, end - v));
        }
        const std::size_t end = auth_hdr.find(',', v);
        return std::string(TrimOws(end == std::string_view::npos ? auth_hdr.substr(v)
                                                                 : auth_hdr.substr(v, end - v)));
    };
    const std::string got_user = find_param("username");
    const std::string got_uri = find_param("uri");
    const std::string got_nc = find_param("nc");
    const std::string got_cnonce = find_param("cnonce");
    const std::string got_resp = find_param("response");
    if (got_user != user || got_uri.empty() || got_resp.empty()) {
        return false;
    }
    const std::string a1_src = std::format("{}:{}:{}", user, realm, pass);
    const std::string a2_src = std::format("{}:{}", method, got_uri);
    auto ha1 = CngHash::ComputeHex(HashAlgorithm::Md5,
                                   std::as_bytes(std::span{a1_src.data(), a1_src.size()}));
    auto ha2 = CngHash::ComputeHex(HashAlgorithm::Md5,
                                   std::as_bytes(std::span{a2_src.data(), a2_src.size()}));
    if (!ha1.has_value() || !ha2.has_value()) {
        return false;
    }
    std::string expected_in;
    if (!got_nc.empty() && !got_cnonce.empty()) {
        expected_in = std::format("{}:{}:{}:{}:auth:{}", *ha1, nonce, got_nc, got_cnonce, *ha2);
    } else {
        expected_in = std::format("{}:{}:{}", *ha1, nonce, *ha2);
    }
    auto expected = CngHash::ComputeHex(HashAlgorithm::Md5, std::as_bytes(std::span{expected_in}));
    return expected.has_value() && ToLowerAscii(got_resp) == *expected;
}

} // namespace

std::byte PatternByteAt(std::uint64_t offset) noexcept {
    std::uint64_t z = (offset >> 3U) + 0x9E3779B97F4A7C15ULL;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    z ^= (z >> 31U);
    return static_cast<std::byte>((z >> ((offset & 7ULL) * 8ULL)) & 0xFFULL);
}

void FillPattern(std::uint64_t offset, std::span<std::byte> out) noexcept {
    for (std::size_t i = 0; i < out.size(); ++i) {
        out[i] = PatternByteAt(offset + i);
    }
}

struct TestServer::Impl {
    SOCKET listen_sock{INVALID_SOCKET};
    bool wsa_initialized{false};

    NCRYPT_PROV_HANDLE ncrypt_prov{0};
    NCRYPT_KEY_HANDLE ncrypt_key{0};
    std::wstring key_name;
    HCERTSTORE mem_store{nullptr};
    PCCERT_CONTEXT cert_ctx{nullptr};
    CredHandle server_cred{};
    bool has_cred{false};

    ~Impl() noexcept { Cleanup(); }

    void Cleanup() noexcept {
        if (has_cred) {
            FreeCredentialsHandle(&server_cred);
            has_cred = false;
        }
        if (cert_ctx != nullptr) {
            CertFreeCertificateContext(cert_ctx);
            cert_ctx = nullptr;
        }
        if (mem_store != nullptr) {
            CertCloseStore(mem_store, 0);
            mem_store = nullptr;
        }
        if (ncrypt_key != 0) {
            NCryptDeleteKey(ncrypt_key, 0);
            ncrypt_key = 0;
        }
        if (ncrypt_prov != 0) {
            NCryptFreeObject(ncrypt_prov);
            ncrypt_prov = 0;
        }
        if (listen_sock != INVALID_SOCKET) {
            closesocket(listen_sock);
            listen_sock = INVALID_SOCKET;
        }
        if (wsa_initialized) {
            WSACleanup();
            wsa_initialized = false;
        }
    }

    bool InitTls(const TestServerOptions& opts, std::vector<std::byte>& cert_der_out) {
        static std::atomic<std::uint64_t> seq{1};
        const std::uint64_t id = seq.fetch_add(1, std::memory_order_relaxed);
        key_name = std::format(L"RdmTestSrvKey_{}_{}", GetCurrentProcessId(), id);

        if (NCryptOpenStorageProvider(&ncrypt_prov, MS_KEY_STORAGE_PROVIDER, 0) != ERROR_SUCCESS) {
            return false;
        }
        if (NCryptCreatePersistedKey(ncrypt_prov, &ncrypt_key, NCRYPT_RSA_ALGORITHM,
                                     key_name.c_str(), 0, NCRYPT_OVERWRITE_KEY_FLAG) !=
            ERROR_SUCCESS) {
            return false;
        }
        DWORD key_len = 2048;
        NCryptSetProperty(ncrypt_key, NCRYPT_LENGTH_PROPERTY, reinterpret_cast<PBYTE>(&key_len),
                          sizeof(key_len), 0);
        if (NCryptFinalizeKey(ncrypt_key, 0) != ERROR_SUCCESS) {
            return false;
        }

        const std::wstring cn_w = Utf8ToWide(opts.tls_cn).value_or(L"localhost");
        const std::wstring subject_str = L"CN=" + cn_w;
        DWORD name_cb = 0;
        if (!CertStrToNameW(X509_ASN_ENCODING, subject_str.c_str(), CERT_X500_NAME_STR, nullptr,
                            nullptr, &name_cb, nullptr)) {
            return false;
        }
        std::vector<BYTE> name_blob_buf(name_cb);
        if (!CertStrToNameW(X509_ASN_ENCODING, subject_str.c_str(), CERT_X500_NAME_STR, nullptr,
                            name_blob_buf.data(), &name_cb, nullptr)) {
            return false;
        }
        CERT_NAME_BLOB subject_blob{name_cb, name_blob_buf.data()};

        // Build SAN extension with DNS=cn_w (and optionally DNS=localhost, IP=127.0.0.1)
        std::array<std::uint8_t, 4> ip4{127, 0, 0, 1};
        std::vector<CERT_ALT_NAME_ENTRY> san_entries;
        CERT_ALT_NAME_ENTRY e_cn{};
        e_cn.dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
        e_cn.pwszDNSName = const_cast<LPWSTR>(cn_w.c_str());
        san_entries.push_back(e_cn);
        if (opts.include_localhost_san) {
            CERT_ALT_NAME_ENTRY e_lh{};
            e_lh.dwAltNameChoice = CERT_ALT_NAME_DNS_NAME;
            e_lh.pwszDNSName = const_cast<LPWSTR>(L"localhost");
            san_entries.push_back(e_lh);

            CERT_ALT_NAME_ENTRY e_ip{};
            e_ip.dwAltNameChoice = CERT_ALT_NAME_IP_ADDRESS;
            e_ip.IPAddress.cbData = 4;
            e_ip.IPAddress.pbData = ip4.data();
            san_entries.push_back(e_ip);
        }
        CERT_ALT_NAME_INFO san_info{static_cast<DWORD>(san_entries.size()), san_entries.data()};

        DWORD san_cb = 0;
        if (!CryptEncodeObjectEx(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2, &san_info, 0, nullptr,
                                 nullptr, &san_cb)) {
            return false;
        }
        std::vector<BYTE> san_buf(san_cb);
        if (!CryptEncodeObjectEx(X509_ASN_ENCODING, szOID_SUBJECT_ALT_NAME2, &san_info, 0, nullptr,
                                 san_buf.data(), &san_cb)) {
            return false;
        }

        // EKU Server Auth + Basic Constraints CA=true (for self-signed root trust in test)
        LPSTR eku_oid = const_cast<LPSTR>(szOID_PKIX_KP_SERVER_AUTH);
        CERT_ENHKEY_USAGE eku{1, &eku_oid};
        DWORD eku_cb = 0;
        CryptEncodeObjectEx(X509_ASN_ENCODING, szOID_ENHANCED_KEY_USAGE, &eku, 0, nullptr, nullptr,
                            &eku_cb);
        std::vector<BYTE> eku_buf(eku_cb);
        CryptEncodeObjectEx(X509_ASN_ENCODING, szOID_ENHANCED_KEY_USAGE, &eku, 0, nullptr,
                            eku_buf.data(), &eku_cb);

        std::array<CERT_EXTENSION, 2> exts{};
        exts[0].pszObjId = const_cast<LPSTR>(szOID_SUBJECT_ALT_NAME2);
        exts[0].fCritical = FALSE;
        exts[0].Value = {san_cb, san_buf.data()};
        exts[1].pszObjId = const_cast<LPSTR>(szOID_ENHANCED_KEY_USAGE);
        exts[1].fCritical = FALSE;
        exts[1].Value = {eku_cb, eku_buf.data()};
        CERT_EXTENSIONS cert_exts{2, exts.data()};

        SYSTEMTIME start_time{};
        SYSTEMTIME end_time{};
        GetSystemTime(&start_time);
        end_time = start_time;
        if (opts.expired_cert) {
            start_time.wYear -= 2;
            end_time.wYear -= 1;
        } else {
            end_time.wYear += 1;
        }

        CRYPT_KEY_PROV_INFO prov_info{};
        prov_info.pwszContainerName = const_cast<LPWSTR>(key_name.c_str());
        prov_info.pwszProvName = const_cast<LPWSTR>(MS_KEY_STORAGE_PROVIDER);
        prov_info.dwProvType = 0;

        CRYPT_ALGORITHM_IDENTIFIER sig_alg{};
        sig_alg.pszObjId = const_cast<LPSTR>(szOID_RSA_SHA256RSA);

        cert_ctx = CertCreateSelfSignCertificate(
            0, &subject_blob, 0, &prov_info, &sig_alg, &start_time, &end_time, &cert_exts);
        if (cert_ctx == nullptr) {
            return false;
        }

        const auto* der_ptr = reinterpret_cast<const std::byte*>(cert_ctx->pbCertEncoded);
        cert_der_out.assign(der_ptr, der_ptr + cert_ctx->cbCertEncoded);

        mem_store = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
        if (mem_store == nullptr) {
            return false;
        }
        PCCERT_CONTEXT store_cert = nullptr;
        if (!CertAddCertificateContextToStore(mem_store, cert_ctx, CERT_STORE_ADD_ALWAYS,
                                              &store_cert)) {
            return false;
        }
        CertSetCertificateContextProperty(store_cert, CERT_KEY_PROV_INFO_PROP_ID, 0, &prov_info);

        SCH_CREDENTIALS creds{};
        creds.dwVersion = SCH_CREDENTIALS_VERSION;
        creds.cCreds = 1;
        creds.paCred = const_cast<PCCERT_CONTEXT*>(&store_cert);
        creds.dwFlags = SCH_USE_STRONG_CRYPTO;

        TimeStamp expiry{};
        const SECURITY_STATUS st = AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_INBOUND, nullptr, &creds,
            nullptr, nullptr, &server_cred, &expiry);
        CertFreeCertificateContext(store_cert);
        if (st != SEC_E_OK) {
            return false;
        }
        has_cred = true;
        return true;
    }
};

TestServer::TestServer(TestServerOptions options)
    : options_(std::move(options)), impl_(std::make_unique<Impl>()) {}

TestServer::~TestServer() noexcept {
    Stop();
}

bool TestServer::Start() {
    WSADATA wsa{};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
        return false;
    }
    impl_->wsa_initialized = true;

    if (options_.use_tls) {
        if (!impl_->InitTls(options_, cert_der_)) {
            return false;
        }
    }

    impl_->listen_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (impl_->listen_sock == INVALID_SOCKET) {
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
    addr.sin_port = 0;

    if (bind(impl_->listen_sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        return false;
    }
    if (listen(impl_->listen_sock, SOMAXCONN) != 0) {
        return false;
    }

    int addr_len = sizeof(addr);
    if (getsockname(impl_->listen_sock, reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
        return false;
    }
    port_ = ntohs(addr.sin_port);

    accept_thread_ = std::jthread([this](std::stop_token st) { AcceptLoop(st); });
    return true;
}

void TestServer::Stop() noexcept {
    accept_thread_.request_stop();
    if (impl_ && impl_->listen_sock != INVALID_SOCKET) {
        closesocket(impl_->listen_sock);
        impl_->listen_sock = INVALID_SOCKET;
    }
    if (accept_thread_.joinable()) {
        accept_thread_.join();
    }
    {
        std::scoped_lock lock(client_threads_mutex_);
        for (const auto s : client_sockets_) {
            if (s != static_cast<std::uintptr_t>(INVALID_SOCKET)) {
                shutdown(static_cast<SOCKET>(s), SD_BOTH);
                closesocket(static_cast<SOCKET>(s));
            }
        }
        client_sockets_.clear();
        for (auto& t : client_threads_) {
            t.request_stop();
        }
        client_threads_.clear();
    }
    if (impl_) {
        impl_->Cleanup();
    }
}

void TestServer::SetRoute(std::string path, RouteConfig config) {
    std::scoped_lock lock(routes_mutex_);
    routes_.insert_or_assign(std::move(path), std::move(config));
}

std::string TestServer::BaseUrl() const {
    return std::format("{}://127.0.0.1:{}", options_.use_tls ? "https" : "http", port_);
}

std::string TestServer::UrlFor(std::string_view path) const {
    return BaseUrl() + std::string(path);
}

std::uint64_t TestServer::RequestCount(std::string_view path) const {
    std::scoped_lock lock(routes_mutex_);
    const auto it = request_counts_.find(path);
    return it == request_counts_.end() ? 0ULL : it->second;
}

void TestServer::AcceptLoop(std::stop_token stop) {
    while (!stop.stop_requested()) {
        sockaddr_in peer{};
        int peer_len = sizeof(peer);
        const SOCKET client = accept(impl_->listen_sock, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (client == INVALID_SOCKET) {
            break;
        }
        std::scoped_lock lock(client_threads_mutex_);
        client_sockets_.push_back(static_cast<std::uintptr_t>(client));
        client_threads_.emplace_back([this, client](std::stop_token) {
            HandleClient(static_cast<std::uintptr_t>(client));
        });
    }
}

void TestServer::HandleClient(std::uintptr_t sock_raw) {
    const SOCKET client = static_cast<SOCKET>(sock_raw);
    const std::uint32_t conn_num = active_connections_.fetch_add(1, std::memory_order_relaxed) + 1;

    std::unique_ptr<SocketChannel> channel;
    if (options_.use_tls) {
        auto tls = std::make_unique<TlsServerChannel>(client, &impl_->server_cred);
        if (!tls->Handshake()) {
            closesocket(client);
            active_connections_.fetch_sub(1, std::memory_order_relaxed);
            return;
        }
        channel = std::move(tls);
    } else {
        channel = std::make_unique<PlainChannel>(client);
    }

    std::string recv_buf;
    char tmp[8192];

    for (;;) {
        std::size_t hdr_end = recv_buf.find("\r\n\r\n");
        while (hdr_end == std::string::npos) {
            const int n = channel->Recv(tmp, sizeof(tmp));
            if (n <= 0) {
                closesocket(client);
                active_connections_.fetch_sub(1, std::memory_order_relaxed);
                return;
            }
            recv_buf.append(tmp, static_cast<std::size_t>(n));
            hdr_end = recv_buf.find("\r\n\r\n");
            if (recv_buf.size() > 65536) {
                closesocket(client);
                active_connections_.fetch_sub(1, std::memory_order_relaxed);
                return;
            }
        }

        ParsedRequest req;
        const std::string head_str = recv_buf.substr(0, hdr_end);
        recv_buf.erase(0, hdr_end + 4);
        if (!ParseHttpRequestHead(head_str, req)) {
            break;
        }

        std::optional<RouteConfig> route;
        std::uint64_t req_index = 0;
        {
            std::scoped_lock lock(routes_mutex_);
            req_index = ++request_counts_[req.path];
            const auto it = routes_.find(req.path);
            if (it != routes_.end()) {
                route = it->second;
            }
        }

        if (!route.has_value()) {
            const std::string resp =
                "HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
            break;
        }

        const bool missing = std::ranges::any_of(route->required_headers, [&](const auto& entry) {
            const auto it = req.headers.find(entry.first);
            return it == req.headers.end() || it->second != entry.second;
        });
        if (missing || std::ranges::any_of(route->forbidden_headers, [&](const auto& name) {
                return req.headers.contains(name);
            })) {
            const std::string resp =
                "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n";
            channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
            break;
        }

        if (route->latency_ms > 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(route->latency_ms));
        }

        const bool client_close = [&]() {
            const auto it = req.headers.find("Connection");
            return it != req.headers.end() && ToLowerAscii(it->second) == "close";
        }();
        const bool keep_alive = route->keep_alive && !client_close;
        const std::string conn_hdr = keep_alive ? "keep-alive" : "close";

        if (route->max_connections > 0 && conn_num > route->max_connections) {
            const std::string resp = std::format(
                "HTTP/1.1 503 Service Unavailable\r\nRetry-After: 1\r\nContent-Length: 0\r\nConnection: {}\r\n\r\n",
                conn_hdr);
            channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
            if (!keep_alive) {
                break;
            }
            continue;
        }

        if (route->fail_status > 0 && req_index <= route->fail_count) {
            std::string resp = std::format("HTTP/1.1 {} {}\r\n", route->fail_status,
                                           StatusReason(route->fail_status));
            if (route->retry_after_sec.has_value()) {
                resp += std::format("Retry-After: {}\r\n", *route->retry_after_sec);
            }
            resp += std::format("Content-Length: 0\r\nConnection: {}\r\n\r\n", conn_hdr);
            channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
            if (!keep_alive) {
                break;
            }
            continue;
        }

        if (!route->basic_user.empty()) {
            const auto it = req.headers.find("Authorization");
            if (it == req.headers.end() ||
                !VerifyBasicAuth(it->second, route->basic_user, route->basic_pass)) {
                const std::string resp = std::format(
                    "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Basic realm=\"rdm\"\r\nContent-Length: 0\r\nConnection: {}\r\n\r\n",
                    conn_hdr);
                channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
                if (!keep_alive) {
                    break;
                }
                continue;
            }
        }

        if (!route->digest_user.empty()) {
            static constexpr std::string_view kNonce = "rdmtestnonce12345";
            const auto it = req.headers.find("Authorization");
            if (it == req.headers.end() ||
                !VerifyDigestAuth(it->second, req.method, route->digest_user, route->digest_pass,
                                  route->digest_realm, kNonce)) {
                const std::string resp = std::format(
                    "HTTP/1.1 401 Unauthorized\r\nWWW-Authenticate: Digest realm=\"{}\", qop=\"auth\", algorithm=MD5, nonce=\"{}\"\r\nContent-Length: 0\r\nConnection: {}\r\n\r\n",
                    route->digest_realm, kNonce, conn_hdr);
                channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
                if (!keep_alive) {
                    break;
                }
                continue;
            }
        }

        if (!route->redirect_to.empty()) {
            const std::string resp = std::format(
                "HTTP/1.1 {} {}\r\nLocation: {}\r\nContent-Length: 0\r\nConnection: {}\r\n\r\n",
                route->redirect_status, StatusReason(route->redirect_status), route->redirect_to,
                conn_hdr);
            channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
            if (!keep_alive) {
                break;
            }
            continue;
        }

        const std::uint64_t total_size =
            route->use_literal_body ? route->literal_body.size() : route->body_size;

        bool is_partial = false;
        std::uint64_t send_begin = 0;
        std::uint64_t send_end = total_size;

        const auto range_it = req.headers.find("Range");
        if (route->support_ranges && range_it != req.headers.end()) {
            bool if_range_ok = true;
            if (route->honor_if_range) {
                const auto ifr = req.headers.find("If-Range");
                if (ifr != req.headers.end()) {
                    if_range_ok =
                        (!route->etag.empty() && ifr->second == route->etag) ||
                        (!route->last_modified.empty() && ifr->second == route->last_modified);
                }
            }
            if (route->require_if_match_instead_of_if_range && range_it->second != "bytes=0-") {
                const auto match = req.headers.find("If-Match");
                if_range_ok = !req.headers.contains("If-Range") && match != req.headers.end() &&
                              match->second == route->etag;
            }
            if (if_range_ok) {
                if (!ParseSingleRange(range_it->second, total_size, send_begin, send_end)) {
                    const std::string resp = std::format(
                        "HTTP/1.1 416 Range Not Satisfiable\r\nContent-Range: bytes */{}\r\nContent-Length: 0\r\nConnection: {}\r\n\r\n",
                        total_size, conn_hdr);
                    channel->SendAll(std::as_bytes(std::span{resp.data(), resp.size()}));
                    if (!keep_alive) {
                        break;
                    }
                    continue;
                }
                is_partial = true;
            }
        }

        const std::uint64_t send_len = send_end - send_begin;
        std::string hdr = is_partial ? "HTTP/1.1 206 Partial Content\r\n" : "HTTP/1.1 200 OK\r\n";
        hdr += std::format("Content-Type: {}\r\n", route->content_type);
        if (route->support_ranges) {
            hdr += "Accept-Ranges: bytes\r\n";
        }
        if (!route->etag.empty()) {
            hdr += std::format("ETag: {}\r\n", route->etag);
        }
        if (!route->last_modified.empty()) {
            hdr += std::format("Last-Modified: {}\r\n", route->last_modified);
        }
        if (!route->content_disposition.empty()) {
            hdr += std::format("Content-Disposition: {}\r\n", route->content_disposition);
        }
        if (is_partial) {
            hdr += std::format("Content-Range: bytes {}-{}/{}\r\n", send_begin, send_end - 1ULL,
                               total_size);
        }
        if (route->chunked && !is_partial) {
            hdr += "Transfer-Encoding: chunked\r\n";
        } else {
            hdr += std::format("Content-Length: {}\r\n", send_len);
        }
        hdr += std::format("Connection: {}\r\n\r\n", conn_hdr);

        if (!channel->SendAll(std::as_bytes(std::span{hdr.data(), hdr.size()}))) {
            break;
        }

        if (req.method != "HEAD") {
            const bool do_rst =
                route->rst_after_bytes.has_value() && req_index <= route->rst_count;
            const std::uint64_t rst_limit = do_rst ? *route->rst_after_bytes : UINT64_MAX;

            std::uint64_t sent_body = 0;
            std::vector<std::byte> chunk_buf(65536);
            while (sent_body < send_len) {
                std::size_t piece = static_cast<std::size_t>(
                    std::min<std::uint64_t>(chunk_buf.size(), send_len - sent_body));
                if (do_rst && sent_body + piece > rst_limit) {
                    piece = static_cast<std::size_t>(
                        rst_limit > sent_body ? (rst_limit - sent_body) : 0);
                }
                if (piece == 0) {
                    LINGER lg{1, 0};
                    setsockopt(client, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg),
                               sizeof(lg));
                    closesocket(client);
                    active_connections_.fetch_sub(1, std::memory_order_relaxed);
                    return;
                }

                const auto out_span = std::span<std::byte>(chunk_buf.data(), piece);
                if (route->use_literal_body) {
                    std::memcpy(out_span.data(),
                                route->literal_body.data() + send_begin + sent_body, piece);
                } else {
                    FillPattern(send_begin + sent_body, out_span);
                }

                if (route->chunked && !is_partial) {
                    const std::string c_hdr = std::format("{:x}\r\n", piece);
                    if (!channel->SendAll(std::as_bytes(std::span{c_hdr.data(), c_hdr.size()})) ||
                        !channel->SendAll(out_span) ||
                        !channel->SendAll(std::as_bytes(std::span{"\r\n", 2}))) {
                        closesocket(client);
                        active_connections_.fetch_sub(1, std::memory_order_relaxed);
                        return;
                    }
                } else {
                    if (!channel->SendAll(out_span)) {
                        closesocket(client);
                        active_connections_.fetch_sub(1, std::memory_order_relaxed);
                        return;
                    }
                }
                sent_body += piece;
                if (do_rst && sent_body >= rst_limit) {
                    LINGER lg{1, 0};
                    setsockopt(client, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&lg),
                               sizeof(lg));
                    closesocket(client);
                    active_connections_.fetch_sub(1, std::memory_order_relaxed);
                    return;
                }
                if (route->throttle_bps > 0) {
                    const auto us = (piece * 1'000'000ULL) / route->throttle_bps;
                    if (us > 0) {
                        std::this_thread::sleep_for(std::chrono::microseconds(us));
                    }
                }
            }
            if (route->chunked && !is_partial) {
                channel->SendAll(std::as_bytes(std::span{"0\r\n\r\n", 5}));
            }
        }

        if (!keep_alive) {
            break;
        }
    }

    closesocket(client);
    active_connections_.fetch_sub(1, std::memory_order_relaxed);
}

} // namespace rdm::testing
