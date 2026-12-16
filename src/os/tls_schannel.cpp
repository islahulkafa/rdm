#include "os/tls_schannel.hpp"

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
#include <windows.h>
#include <wincrypt.h>
#include <subauth.h>
#include <schannel.h>
#include <security.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <format>
#include <mutex>

#include "base/utf.hpp"

namespace rdm {

namespace {

class SharedClientCredentials {
public:
    static Result<CredHandle*> Get() {
        static SharedClientCredentials instance;
        std::scoped_lock lock(instance.mutex_);
        if (instance.initialized_) {
            return &instance.cred_;
        }

        TLS_PARAMETERS tls_params{};
        // Leave grbitDisabledProtocols = 0 so OS defaults apply (TLS 1.3 on Win11, TLS 1.2 on Win10).
        SCH_CREDENTIALS sch_creds{};
        sch_creds.dwVersion = SCH_CREDENTIALS_VERSION;
        sch_creds.cTlsParameters = 1;
        sch_creds.pTlsParameters = &tls_params;
        sch_creds.dwFlags =
            SCH_CRED_MANUAL_CRED_VALIDATION | SCH_CRED_NO_DEFAULT_CREDS | SCH_USE_STRONG_CRYPTO;

        TimeStamp expiry{};
        const SECURITY_STATUS st = AcquireCredentialsHandleW(
            nullptr, const_cast<LPWSTR>(UNISP_NAME_W), SECPKG_CRED_OUTBOUND, nullptr, &sch_creds,
            nullptr, nullptr, &instance.cred_, &expiry);
        if (st != SEC_E_OK) {
            return MakeError(ErrorCode::TlsError,
                             std::format("AcquireCredentialsHandleW failed: 0x{:08x}",
                                         static_cast<unsigned long>(st)),
                             static_cast<int>(st));
        }
        instance.initialized_ = true;
        return &instance.cred_;
    }

private:
    SharedClientCredentials() = default;
    ~SharedClientCredentials() noexcept {
        if (initialized_) {
            FreeCredentialsHandle(&cred_);
        }
    }

    std::mutex mutex_;
    CredHandle cred_{};
    bool initialized_{false};
};

Result<void> VerifyServerCertificate(CtxtHandle* ctxt, const std::wstring& target_host_w,
                                     const TlsConfig& cfg) {
    PCCERT_CONTEXT peer_cert = nullptr;
    const SECURITY_STATUS qst =
        QueryContextAttributesW(ctxt, SECPKG_ATTR_REMOTE_CERT_CONTEXT, &peer_cert);
    if (qst != SEC_E_OK || peer_cert == nullptr) {
        return MakeError(ErrorCode::TlsError, "Failed to query peer certificate",
                         static_cast<int>(qst));
    }

    struct CertCleanup {
        PCCERT_CONTEXT peer{nullptr};
        HCERTSTORE extra_mem{nullptr};
        HCERTSTORE sys_root{nullptr};
        HCERTSTORE collection{nullptr};
        HCERTCHAINENGINE engine{nullptr};
        PCCERT_CHAIN_CONTEXT chain{nullptr};

        ~CertCleanup() noexcept {
            if (chain != nullptr) {
                CertFreeCertificateChain(chain);
            }
            if (engine != nullptr) {
                CertFreeCertificateChainEngine(engine);
            }
            if (collection != nullptr) {
                CertCloseStore(collection, 0);
            }
            if (sys_root != nullptr) {
                CertCloseStore(sys_root, 0);
            }
            if (extra_mem != nullptr) {
                CertCloseStore(extra_mem, 0);
            }
            if (peer != nullptr) {
                CertFreeCertificateContext(peer);
            }
        }
    } cleanup;
    cleanup.peer = peer_cert;

    HCERTCHAINENGINE engine = HCCE_CURRENT_USER;
    if (!cfg.extra_trust_roots.empty()) {
        cleanup.collection = CertOpenStore(CERT_STORE_PROV_COLLECTION, 0, 0, 0, nullptr);
        cleanup.extra_mem = CertOpenStore(CERT_STORE_PROV_MEMORY, 0, 0, 0, nullptr);
        cleanup.sys_root = CertOpenSystemStoreW(0, L"ROOT");
        if (cleanup.collection == nullptr || cleanup.extra_mem == nullptr) {
            return MakeError(ErrorCode::TlsError, "Failed to create custom trust store");
        }
        for (const auto& der : cfg.extra_trust_roots) {
            if (!CertAddEncodedCertificateToStore(
                    cleanup.extra_mem, X509_ASN_ENCODING | PKCS_7_ASN_ENCODING,
                    reinterpret_cast<const BYTE*>(der.data()), static_cast<DWORD>(der.size()),
                    CERT_STORE_ADD_ALWAYS, nullptr)) {
                return MakeError(ErrorCode::TlsError, "Invalid certificate in extra_trust_roots",
                                 static_cast<int>(GetLastError()));
            }
        }
        if (cleanup.sys_root != nullptr) {
            CertAddStoreToCollection(cleanup.collection, cleanup.sys_root, 0, 0);
        }
        CertAddStoreToCollection(cleanup.collection, cleanup.extra_mem, 0, 1);

        CERT_CHAIN_ENGINE_CONFIG eng_cfg{};
        eng_cfg.cbSize = sizeof(eng_cfg);
        eng_cfg.hExclusiveRoot = cleanup.collection;
        if (!CertCreateCertificateChainEngine(&eng_cfg, &cleanup.engine)) {
            return MakeError(ErrorCode::TlsError, "CertCreateCertificateChainEngine failed",
                             static_cast<int>(GetLastError()));
        }
        engine = cleanup.engine;
    }

    CERT_CHAIN_PARA chain_para{};
    chain_para.cbSize = sizeof(chain_para);
    const DWORD chain_flags = cfg.check_revocation ? CERT_CHAIN_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT
                                                   : CERT_CHAIN_CACHE_ONLY_URL_RETRIEVAL;
    if (!CertGetCertificateChain(engine, peer_cert, nullptr, peer_cert->hCertStore, &chain_para,
                                 chain_flags, nullptr, &cleanup.chain)) {
        return MakeError(ErrorCode::TlsError, "CertGetCertificateChain failed",
                         static_cast<int>(GetLastError()));
    }

    SSL_EXTRA_CERT_CHAIN_POLICY_PARA ssl_para{};
    ssl_para.cbSize = sizeof(ssl_para);
    ssl_para.dwAuthType = AUTHTYPE_SERVER;
    ssl_para.pwszServerName = const_cast<LPWSTR>(target_host_w.c_str());

    CERT_CHAIN_POLICY_PARA policy_para{};
    policy_para.cbSize = sizeof(policy_para);
    policy_para.pvExtraPolicyPara = &ssl_para;

    CERT_CHAIN_POLICY_STATUS policy_status{};
    policy_status.cbSize = sizeof(policy_status);
    if (!CertVerifyCertificateChainPolicy(CERT_CHAIN_POLICY_SSL, cleanup.chain, &policy_para,
                                          &policy_status)) {
        return MakeError(ErrorCode::TlsError, "CertVerifyCertificateChainPolicy failed",
                         static_cast<int>(GetLastError()));
    }
    if (policy_status.dwError != 0) {
        return MakeError(ErrorCode::TlsError,
                         std::format("Certificate verification failed: 0x{:08x}",
                                     static_cast<unsigned long>(policy_status.dwError)),
                         static_cast<int>(policy_status.dwError));
    }
    return {};
}

} // namespace

struct AsyncTlsStream::Impl {
    std::shared_ptr<AsyncSocket> socket;
    std::string target_host;
    std::wstring target_host_w;
    TlsConfig config;

    CredHandle* cred{nullptr};
    CtxtHandle ctxt{};
    bool has_ctxt{false};
    std::atomic<bool> established{false};
    bool eof{false};
    SecPkgContext_StreamSizes stream_sizes{};

    std::vector<std::byte> enc_in;
    std::vector<std::byte> dec_out;
    std::array<std::byte, 32768> io_scratch{};

    HandshakeCallback handshake_cb;
    IoCallback read_cb;
    IoCallback write_cb;

    ~Impl() noexcept {
        if (has_ctxt) {
            DeleteSecurityContext(&ctxt);
            has_ctxt = false;
        }
    }
};

AsyncTlsStream::AsyncTlsStream(std::shared_ptr<AsyncSocket> socket, std::string target_host,
                               TlsConfig config)
    : impl_(std::make_unique<Impl>()) {
    impl_->socket = std::move(socket);
    impl_->target_host = std::move(target_host);
    impl_->target_host_w = Utf8ToWide(impl_->target_host).value_or(L"");
    impl_->config = std::move(config);
}

AsyncTlsStream::~AsyncTlsStream() noexcept {
    Close();
}

std::shared_ptr<AsyncTlsStream> AsyncTlsStream::Create(std::shared_ptr<AsyncSocket> socket,
                                                       std::string target_host, TlsConfig config) {
    return std::shared_ptr<AsyncTlsStream>(
        new AsyncTlsStream(std::move(socket), std::move(target_host), std::move(config)));
}

bool AsyncTlsStream::IsEstablished() const noexcept {
    return impl_ && impl_->established.load(std::memory_order_acquire);
}

void AsyncTlsStream::Close() noexcept {
    if (impl_ && impl_->socket) {
        impl_->socket->Close();
    }
}

void AsyncTlsStream::AsyncHandshake(HandshakeCallback cb) {
    auto cred_res = SharedClientCredentials::Get();
    if (!cred_res.has_value()) {
        cb(std::unexpected(cred_res.error()));
        return;
    }
    impl_->cred = *cred_res;
    impl_->handshake_cb = std::move(cb);
    StepHandshake();
}

void AsyncTlsStream::StepHandshake() {
    auto self = shared_from_this();
    for (;;) {
        const bool is_initial = !impl_->has_ctxt;
        if (!is_initial && impl_->enc_in.empty()) {
            RecvHandshakeBytes();
            return;
        }

        SecBuffer in_sec[2]{};
        DWORD in_count = 0;
        if (!is_initial) {
            in_sec[0].pvBuffer = impl_->enc_in.data();
            in_sec[0].cbBuffer = static_cast<unsigned long>(impl_->enc_in.size());
            in_sec[0].BufferType = SECBUFFER_TOKEN;
            in_sec[1].BufferType = SECBUFFER_EMPTY;
            in_count = 2;
        }
        SecBufferDesc in_desc{SECBUFFER_VERSION, in_count, in_sec};

        SecBuffer out_sec[1]{};
        out_sec[0].BufferType = SECBUFFER_TOKEN;
        SecBufferDesc out_desc{SECBUFFER_VERSION, 1, out_sec};

        const DWORD req_flags = ISC_REQ_SEQUENCE_DETECT | ISC_REQ_REPLAY_DETECT |
                                ISC_REQ_CONFIDENTIALITY | ISC_REQ_EXTENDED_ERROR |
                                ISC_REQ_ALLOCATE_MEMORY | ISC_REQ_STREAM |
                                ISC_REQ_USE_SUPPLIED_CREDS;
        DWORD out_flags = 0;
        TimeStamp expiry{};

        const SECURITY_STATUS st = InitializeSecurityContextW(
            impl_->cred, is_initial ? nullptr : &impl_->ctxt,
            const_cast<LPWSTR>(impl_->target_host_w.c_str()), req_flags, 0, 0,
            is_initial ? nullptr : &in_desc, 0, &impl_->ctxt, &out_desc, &out_flags, &expiry);
        impl_->has_ctxt = true;

        std::vector<std::byte> token_to_send;
        if (out_sec[0].cbBuffer > 0 && out_sec[0].pvBuffer != nullptr) {
            const auto* p = static_cast<const std::byte*>(out_sec[0].pvBuffer);
            token_to_send.assign(p, p + out_sec[0].cbBuffer);
            FreeContextBuffer(out_sec[0].pvBuffer);
        }

        if (st == SEC_E_INCOMPLETE_MESSAGE) {
            RecvHandshakeBytes();
            return;
        }

        if (!is_initial) {
            if (in_sec[1].BufferType == SECBUFFER_EXTRA && in_sec[1].cbBuffer > 0) {
                const std::size_t extra = in_sec[1].cbBuffer;
                const std::size_t used = impl_->enc_in.size() - extra;
                impl_->enc_in.erase(impl_->enc_in.begin(),
                                    impl_->enc_in.begin() + static_cast<std::ptrdiff_t>(used));
            } else {
                impl_->enc_in.clear();
            }
        }

        if (st == SEC_E_OK) {
            auto complete_handshake = [self]() {
                auto verify = VerifyServerCertificate(&self->impl_->ctxt,
                                                      self->impl_->target_host_w,
                                                      self->impl_->config);
                if (!verify.has_value()) {
                    auto cb = std::move(self->impl_->handshake_cb);
                    if (cb) {
                        cb(std::unexpected(verify.error()));
                    }
                    return;
                }
                QueryContextAttributesW(&self->impl_->ctxt, SECPKG_ATTR_STREAM_SIZES,
                                        &self->impl_->stream_sizes);
                self->impl_->established.store(true, std::memory_order_release);
                auto cb = std::move(self->impl_->handshake_cb);
                if (cb) {
                    cb({});
                }
            };

            if (!token_to_send.empty()) {
                auto send_buf = std::make_shared<std::vector<std::byte>>(std::move(token_to_send));
                auto start = impl_->socket->AsyncSend(
                    *send_buf, [self, send_buf, complete_handshake](DWORD err, DWORD) {
                        if (err != 0) {
                            auto cb = std::move(self->impl_->handshake_cb);
                            if (cb) {
                                cb(MakeError(ErrorCode::TlsError, "TLS handshake send failed",
                                             static_cast<int>(err)));
                            }
                            return;
                        }
                        complete_handshake();
                    });
                if (start.pending) {
                    return;
                }
                if (start.error != 0) {
                    auto cb = std::move(impl_->handshake_cb);
                    if (cb) {
                        cb(MakeError(ErrorCode::TlsError, "TLS handshake send failed",
                                     static_cast<int>(start.error)));
                    }
                    return;
                }
            }
            complete_handshake();
            return;
        }

        if (st != SEC_I_CONTINUE_NEEDED) {
            auto cb = std::move(impl_->handshake_cb);
            if (cb) {
                cb(MakeError(ErrorCode::TlsError,
                             std::format("InitializeSecurityContextW failed: 0x{:08x}",
                                         static_cast<unsigned long>(st)),
                             static_cast<int>(st)));
            }
            return;
        }

        if (!token_to_send.empty()) {
            SendHandshakeToken(std::move(token_to_send), impl_->enc_in.empty());
            return;
        }
    }
}

void AsyncTlsStream::SendHandshakeToken(std::vector<std::byte> token, bool recv_after) {
    auto self = shared_from_this();
    auto buf = std::make_shared<std::vector<std::byte>>(std::move(token));
    std::size_t off = 0;
    while (off < buf->size()) {
        const auto slice = std::span<const std::byte>(buf->data() + off, buf->size() - off);
        auto start = impl_->socket->AsyncSend(
            slice, [self, buf, off, recv_after](DWORD err, DWORD bytes) {
                if (err != 0) {
                    auto cb = std::move(self->impl_->handshake_cb);
                    if (cb) {
                        cb(MakeError(ErrorCode::TlsError, "TLS handshake send failed",
                                     static_cast<int>(err)));
                    }
                    return;
                }
                const std::size_t next_off = off + bytes;
                if (next_off < buf->size()) {
                    std::vector<std::byte> rem(buf->begin() + static_cast<std::ptrdiff_t>(next_off),
                                               buf->end());
                    self->SendHandshakeToken(std::move(rem), recv_after);
                    return;
                }
                if (recv_after) {
                    self->RecvHandshakeBytes();
                } else {
                    self->StepHandshake();
                }
            });
        if (start.pending) {
            return;
        }
        if (start.error != 0) {
            auto cb = std::move(impl_->handshake_cb);
            if (cb) {
                cb(MakeError(ErrorCode::TlsError, "TLS handshake send failed",
                             static_cast<int>(start.error)));
            }
            return;
        }
        off += start.bytes;
    }
    if (recv_after) {
        RecvHandshakeBytes();
    } else {
        StepHandshake();
    }
}

void AsyncTlsStream::RecvHandshakeBytes() {
    auto self = shared_from_this();
    auto start = impl_->socket->AsyncRecv(impl_->io_scratch, [self](DWORD err, DWORD bytes) {
        if (err != 0 || bytes == 0) {
            auto cb = std::move(self->impl_->handshake_cb);
            if (cb) {
                cb(MakeError(ErrorCode::TlsError, "TLS handshake peer closed or failed",
                             static_cast<int>(err)));
            }
            return;
        }
        self->impl_->enc_in.insert(self->impl_->enc_in.end(), self->impl_->io_scratch.begin(),
                                   self->impl_->io_scratch.begin() +
                                       static_cast<std::ptrdiff_t>(bytes));
        self->StepHandshake();
    });
    if (start.pending) {
        return;
    }
    if (start.error != 0 || start.bytes == 0) {
        auto cb = std::move(impl_->handshake_cb);
        if (cb) {
            cb(MakeError(ErrorCode::TlsError, "TLS handshake peer closed or failed",
                         static_cast<int>(start.error)));
        }
        return;
    }
    impl_->enc_in.insert(impl_->enc_in.end(), impl_->io_scratch.begin(),
                         impl_->io_scratch.begin() + static_cast<std::ptrdiff_t>(start.bytes));
    StepHandshake();
}

void AsyncTlsStream::AsyncRead(std::span<std::byte> plain_out, IoCallback cb) {
    impl_->read_cb = std::move(cb);
    if (auto sync_res = StepReadNonRecursive(plain_out)) {
        auto done_cb = std::move(impl_->read_cb);
        if (done_cb) {
            done_cb(std::move(*sync_res));
        }
    }
}

std::optional<Result<std::size_t>> AsyncTlsStream::TryReadOrAsync(
    std::span<std::byte> plain_out, IoCallback cb) {
    impl_->read_cb = std::move(cb);
    auto sync_res = StepReadNonRecursive(plain_out);
    if (sync_res.has_value()) {
        impl_->read_cb = nullptr;
    }
    return sync_res;
}

void AsyncTlsStream::StepRead(std::span<std::byte> plain_out) {
    if (auto sync_res = StepReadNonRecursive(plain_out)) {
        auto cb = std::move(impl_->read_cb);
        if (cb) {
            cb(std::move(*sync_res));
        }
    }
}

std::optional<Result<std::size_t>> AsyncTlsStream::StepReadNonRecursive(
    std::span<std::byte> plain_out) {
    auto self = shared_from_this();

    for (;;) {
        if (!impl_->dec_out.empty()) {
            const std::size_t take = std::min(plain_out.size(), impl_->dec_out.size());
            std::memcpy(plain_out.data(), impl_->dec_out.data(), take);
            impl_->dec_out.erase(impl_->dec_out.begin(),
                                 impl_->dec_out.begin() + static_cast<std::ptrdiff_t>(take));
            return Result<std::size_t>(take);
        }
        if (impl_->eof) {
            return Result<std::size_t>(std::size_t{0});
        }

        if (!impl_->enc_in.empty()) {
            SecBuffer bufs[4]{};
            bufs[0].pvBuffer = impl_->enc_in.data();
            bufs[0].cbBuffer = static_cast<unsigned long>(impl_->enc_in.size());
            bufs[0].BufferType = SECBUFFER_DATA;
            bufs[1].BufferType = SECBUFFER_EMPTY;
            bufs[2].BufferType = SECBUFFER_EMPTY;
            bufs[3].BufferType = SECBUFFER_EMPTY;
            SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

            const SECURITY_STATUS st = DecryptMessage(&impl_->ctxt, &desc, 0, nullptr);
            if (st == SEC_E_OK || st == SEC_I_RENEGOTIATE) {
                std::vector<std::byte> leftover;
                for (const auto& b : bufs) {
                    if (b.BufferType == SECBUFFER_DATA && b.cbBuffer > 0 && b.pvBuffer != nullptr) {
                        const auto* p = static_cast<const std::byte*>(b.pvBuffer);
                        impl_->dec_out.insert(impl_->dec_out.end(), p, p + b.cbBuffer);
                    } else if (b.BufferType == SECBUFFER_EXTRA && b.cbBuffer > 0 &&
                               b.pvBuffer != nullptr) {
                        const auto* p = static_cast<const std::byte*>(b.pvBuffer);
                        leftover.assign(p, p + b.cbBuffer);
                    }
                }
                impl_->enc_in = std::move(leftover);
                if (!impl_->dec_out.empty()) {
                    continue;
                }
                if (st == SEC_I_RENEGOTIATE) {
                    impl_->handshake_cb = [self, plain_out](Result<void> res) {
                        if (!res.has_value()) {
                            auto cb = std::move(self->impl_->read_cb);
                            if (cb) {
                                cb(std::unexpected(res.error()));
                            }
                            return;
                        }
                        self->StepRead(plain_out);
                    };
                    StepHandshake();
                    return std::nullopt;
                }
                continue;
            }
            if (st == SEC_I_CONTEXT_EXPIRED) {
                impl_->eof = true;
                impl_->enc_in.clear();
                return Result<std::size_t>(std::size_t{0});
            }
            if (st != SEC_E_INCOMPLETE_MESSAGE) {
                return MakeError(ErrorCode::TlsError,
                                 std::format("DecryptMessage failed: 0x{:08x}",
                                             static_cast<unsigned long>(st)),
                                 static_cast<int>(st));
            }
        }

        auto start = impl_->socket->AsyncRecv(
            impl_->io_scratch, [self, plain_out](DWORD err, DWORD bytes) {
                auto finish = [&](Result<std::size_t> res) {
                    auto cb = std::move(self->impl_->read_cb);
                    if (cb) {
                        cb(std::move(res));
                    }
                };
                if (err != 0) {
                    finish(MakeError(ErrorCode::NetworkError, "TLS socket recv failed",
                                     static_cast<int>(err)));
                    return;
                }
                if (bytes == 0) {
                    self->impl_->eof = true;
                    finish(std::size_t{0});
                    return;
                }
                self->impl_->enc_in.insert(
                    self->impl_->enc_in.end(), self->impl_->io_scratch.begin(),
                    self->impl_->io_scratch.begin() + static_cast<std::ptrdiff_t>(bytes));
                self->StepRead(plain_out);
            });
        if (start.pending) {
            return std::nullopt;
        }
        if (start.error != 0) {
            return MakeError(ErrorCode::NetworkError, "TLS socket recv failed",
                             static_cast<int>(start.error));
        }
        if (start.bytes == 0) {
            impl_->eof = true;
            return Result<std::size_t>(std::size_t{0});
        }
        impl_->enc_in.insert(impl_->enc_in.end(), impl_->io_scratch.begin(),
                             impl_->io_scratch.begin() + static_cast<std::ptrdiff_t>(start.bytes));
    }
}

void AsyncTlsStream::AsyncWrite(std::span<const std::byte> plain_in, IoCallback cb) {
    if (!IsEstablished()) {
        cb(MakeError(ErrorCode::TlsError, "TLS stream not established"));
        return;
    }
    if (plain_in.empty()) {
        cb(std::size_t{0});
        return;
    }

    const std::size_t max_chunk =
        std::max<std::size_t>(impl_->stream_sizes.cbMaximumMessage, 1024);
    const std::size_t take = std::min(plain_in.size(), max_chunk);

    auto frame = std::make_shared<std::vector<std::byte>>(
        impl_->stream_sizes.cbHeader + take + impl_->stream_sizes.cbTrailer);
    std::memcpy(frame->data() + impl_->stream_sizes.cbHeader, plain_in.data(), take);

    SecBuffer bufs[4]{};
    bufs[0].pvBuffer = frame->data();
    bufs[0].cbBuffer = impl_->stream_sizes.cbHeader;
    bufs[0].BufferType = SECBUFFER_STREAM_HEADER;
    bufs[1].pvBuffer = frame->data() + impl_->stream_sizes.cbHeader;
    bufs[1].cbBuffer = static_cast<unsigned long>(take);
    bufs[1].BufferType = SECBUFFER_DATA;
    bufs[2].pvBuffer = frame->data() + impl_->stream_sizes.cbHeader + take;
    bufs[2].cbBuffer = impl_->stream_sizes.cbTrailer;
    bufs[2].BufferType = SECBUFFER_STREAM_TRAILER;
    bufs[3].BufferType = SECBUFFER_EMPTY;
    SecBufferDesc desc{SECBUFFER_VERSION, 4, bufs};

    const SECURITY_STATUS st = EncryptMessage(&impl_->ctxt, 0, &desc, 0);
    if (st != SEC_E_OK) {
        cb(MakeError(ErrorCode::TlsError,
                     std::format("EncryptMessage failed: 0x{:08x}",
                                 static_cast<unsigned long>(st)),
                     static_cast<int>(st)));
        return;
    }

    frame->resize(bufs[0].cbBuffer + bufs[1].cbBuffer + bufs[2].cbBuffer);
    impl_->write_cb = std::move(cb);
    SendWriteFrames(std::move(frame), take);
}

void AsyncTlsStream::SendWriteFrames(std::shared_ptr<std::vector<std::byte>> wire_buf,
                                     std::size_t plain_len) {
    auto self = shared_from_this();
    auto finish_write = [self](Result<std::size_t> res) {
        auto cb = std::move(self->impl_->write_cb);
        if (cb) {
            cb(std::move(res));
        }
    };
    std::size_t off = 0;
    while (off < wire_buf->size()) {
        const auto slice =
            std::span<const std::byte>(wire_buf->data() + off, wire_buf->size() - off);
        auto start = impl_->socket->AsyncSend(
            slice, [self, wire_buf, off, plain_len, finish_write](DWORD err, DWORD bytes) {
                if (err != 0) {
                    finish_write(MakeError(ErrorCode::NetworkError, "TLS socket send failed",
                                           static_cast<int>(err)));
                    return;
                }
                const std::size_t next_off = off + bytes;
                if (next_off < wire_buf->size()) {
                    auto rem = std::make_shared<std::vector<std::byte>>(
                        wire_buf->begin() + static_cast<std::ptrdiff_t>(next_off), wire_buf->end());
                    self->SendWriteFrames(std::move(rem), plain_len);
                    return;
                }
                finish_write(plain_len);
            });
        if (start.pending) {
            return;
        }
        if (start.error != 0) {
            finish_write(MakeError(ErrorCode::NetworkError, "TLS socket send failed",
                                   static_cast<int>(start.error)));
            return;
        }
        off += start.bytes;
    }
    finish_write(plain_len);
}

} // namespace rdm
