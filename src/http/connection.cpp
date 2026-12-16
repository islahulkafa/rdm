#include "http/connection.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstring>
#include <format>
#include <mutex>

#include "http/auth.hpp"
#include "http/chunked.hpp"
#include "http/request.hpp"

namespace rdm {

namespace {

bool StartsWithIgnoreCase(std::string_view s, std::string_view prefix) noexcept {
    if (s.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(s[i])) !=
            std::tolower(static_cast<unsigned char>(prefix[i]))) {
            return false;
        }
    }
    return true;
}

bool IsRedirectStatus(int status) noexcept {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

} // namespace

struct HttpStreamRequest::Impl {
    IoContext* ctx{nullptr};
    HttpConnectionPool* pool{nullptr};
    HttpStreamOptions opts;
    Url initial_url;
    Url current_url;
    CookieJar cookies;

    HeadersCallback on_headers;
    DataCallback on_data;
    DoneCallback on_done;

    std::mutex mutex;
    ConnectionKey current_key;
    std::shared_ptr<TransportStream> stream;
    HttpResponseParser header_parser;
    ChunkedDecoder chunked_decoder;
    bool headers_done{false};
    bool paused{false};
    bool reading_in_flight{false};
    bool cancelled{false};
    bool finished{false};
    bool headers_notified{false};

    std::uint64_t body_received{0};
    int redirects_left{20};
    bool tried_auth{false};
    bool tried_proxy_auth{false};
    std::string auth_header;
    std::string proxy_auth_header;
    std::uint32_t digest_nc{1};

    std::chrono::steady_clock::time_point last_progress{};
    IoOp timer_op{};
    IoOp pace_op{};
    std::array<std::byte, 65536> read_buf{};
};

std::shared_ptr<HttpStreamRequest> HttpStreamRequest::Start(
    IoContext& ctx, HttpConnectionPool& pool, HttpStreamOptions options, HeadersCallback on_headers,
    DataCallback on_data, DoneCallback on_done) {
    auto req = std::shared_ptr<HttpStreamRequest>(new HttpStreamRequest());
    req->impl_ = std::make_unique<Impl>();
    req->impl_->ctx = &ctx;
    req->impl_->pool = &pool;
    req->impl_->initial_url = options.url;
    req->impl_->current_url = options.url;
    req->impl_->redirects_left = options.max_redirects;
    if (!options.initial_cookies.empty()) {
        req->impl_->cookies.SetUserCookies(options.initial_cookies);
    }
    if (options.username.empty() && !options.url.username.empty()) {
        options.username = options.url.username;
        options.password = options.url.password;
    }
    req->impl_->opts = std::move(options);
    req->impl_->on_headers = std::move(on_headers);
    req->impl_->on_data = std::move(on_data);
    req->impl_->on_done = std::move(on_done);
    req->impl_->last_progress = std::chrono::steady_clock::now();

    req->ArmTimer();
    req->BeginAttempt();
    return req;
}

void HttpStreamRequest::ArmTimer() {
    auto self = shared_from_this();
    impl_->timer_op.ResetOverlapped();
    impl_->timer_op.user_data = this;
    impl_->timer_op.owner_ref = self;
    impl_->timer_op.complete = [](IoOp* op, DWORD, DWORD) {
        auto* req = static_cast<HttpStreamRequest*>(op->user_data);
        bool stall = false;
        std::shared_ptr<TransportStream> to_close;
        {
            std::scoped_lock lock(req->impl_->mutex);
            if (req->impl_->finished || req->impl_->cancelled) {
                return;
            }
            if (!req->impl_->paused) {
                const auto elapsed = std::chrono::steady_clock::now() - req->impl_->last_progress;
                if (elapsed >= req->impl_->opts.stall_timeout) {
                    stall = true;
                    to_close = req->impl_->stream;
                }
            }
        }
        if (stall) {
            if (to_close) {
                to_close->Close();
            }
            req->Finish(MakeError(ErrorCode::Timeout, "HTTP connection stalled"), false);
            return;
        }
        req->ArmTimer();
    };
    impl_->ctx->ScheduleAfter(std::chrono::milliseconds(1000), &impl_->timer_op);
}

void HttpStreamRequest::BeginAttempt() {
    Url url;
    ProxyConfig proxy;
    TlsConfig tls;
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->cancelled || impl_->finished) {
            return;
        }
        url = impl_->current_url;
        proxy = impl_->opts.proxy;
        tls = impl_->opts.tls;
        impl_->header_parser.Reset();
        impl_->chunked_decoder.Reset();
        impl_->headers_done = false;
        impl_->body_received = 0;
        impl_->last_progress = std::chrono::steady_clock::now();
    }

    ConnectionKey key;
    key.scheme = url.scheme;
    key.ascii_host = url.ascii_host;
    key.port = url.EffectivePort();

    if (proxy.mode == ProxyMode::System) {
        const auto resolved = ResolveSystemProxyForUrl(url.Canonical());
        key.proxy_mode = resolved.effective_mode;
        key.proxy_host = resolved.host;
        key.proxy_port = resolved.port;
    } else {
        key.proxy_mode = proxy.mode;
        key.proxy_host = proxy.host;
        key.proxy_port = proxy.port;
    }

    {
        std::scoped_lock lock(impl_->mutex);
        impl_->current_key = key;
    }

    auto self = shared_from_this();
    impl_->pool->Acquire(key, proxy, tls, [self](Result<std::shared_ptr<TransportStream>> res) {
        if (!res.has_value()) {
            self->Finish(std::unexpected(res.error()), false);
            return;
        }
        {
            std::scoped_lock lock(self->impl_->mutex);
            if (self->impl_->cancelled || self->impl_->finished) {
                (*res)->Close();
                return;
            }
            self->impl_->stream = std::move(*res);
        }
        self->SendRequest();
    });
}

void HttpStreamRequest::SendRequest() {
    HttpRequest req;
    std::shared_ptr<TransportStream> stream;
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->cancelled || impl_->finished || !impl_->stream) {
            return;
        }
        stream = impl_->stream;
        req.method = impl_->opts.method;
        req.url = impl_->current_url;
        req.use_proxy_absolute_uri =
            (impl_->current_key.proxy_mode == ProxyMode::Http && !impl_->current_url.IsHttps());
        req.range = impl_->opts.range;
        req.if_range = impl_->opts.if_range;
        req.user_agent = impl_->opts.user_agent;
        req.referer = impl_->opts.referer;
        const bool same_origin = impl_->current_url.SameOrigin(impl_->initial_url);
        req.cookie = impl_->cookies.HeaderFor(impl_->current_url, same_origin);
        if (!impl_->auth_header.empty()) {
            req.authorization = impl_->auth_header;
        } else if (same_origin && !impl_->opts.username.empty()) {
            req.authorization =
                BuildBasicAuthorization(impl_->opts.username, impl_->opts.password);
        }
        req.proxy_authorization = impl_->proxy_auth_header;
        req.extra_headers = impl_->opts.extra_headers;
        req.keep_alive = true;
    }

    const std::string wire = req.Serialize();
    std::vector<std::byte> bytes(wire.size());
    std::memcpy(bytes.data(), wire.data(), wire.size());

    auto self = shared_from_this();
    stream->AsyncWriteAll(std::move(bytes), [self](Result<void> wr) {
        if (!wr.has_value()) {
            self->Finish(std::unexpected(wr.error()), false);
            return;
        }
        self->ReadLoop();
    });
}

void HttpStreamRequest::ReadLoop() {
    auto self = shared_from_this();
    for (;;) {
        std::shared_ptr<TransportStream> stream;
        std::size_t allowed = impl_->read_buf.size();
        {
            std::scoped_lock lock(impl_->mutex);
            if (impl_->cancelled || impl_->finished || impl_->paused || impl_->reading_in_flight ||
                !impl_->stream) {
                return;
            }
            stream = impl_->stream;
            if (impl_->headers_done && impl_->opts.rate_limiter != nullptr &&
                impl_->opts.rate_limiter->Rate() > 0) {
                allowed = impl_->opts.rate_limiter->Request(impl_->read_buf.size());
                if (allowed == 0) {
                    const auto wait = std::max(impl_->opts.rate_limiter->WaitHint(4096),
                                               std::chrono::milliseconds(5));
                    impl_->pace_op.ResetOverlapped();
                    impl_->pace_op.user_data = this;
                    impl_->pace_op.owner_ref = self;
                    impl_->pace_op.complete = [](IoOp* op, DWORD, DWORD) {
                        static_cast<HttpStreamRequest*>(op->user_data)->ReadLoop();
                    };
                    impl_->ctx->ScheduleAfter(wait, &impl_->pace_op);
                    return;
                }
            }
            impl_->reading_in_flight = true;
        }

        auto sync_res = stream->TryReadOrAsync(
            std::span<std::byte>(impl_->read_buf.data(), allowed),
            [self](Result<std::size_t> rd) {
                if (self->ProcessReadResult(std::move(rd))) {
                    self->ReadLoop();
                }
            });
        if (!sync_res.has_value()) {
            return;
        }
        if (!ProcessReadResult(std::move(*sync_res))) {
            return;
        }
    }
}

bool HttpStreamRequest::ProcessReadResult(Result<std::size_t> rd) {
    {
        std::scoped_lock lock(impl_->mutex);
        impl_->reading_in_flight = false;
        if (impl_->cancelled || impl_->finished) {
            return false;
        }
        impl_->last_progress = std::chrono::steady_clock::now();
    }

    if (!rd.has_value()) {
        Finish(std::unexpected(rd.error()), false);
        return false;
    }

    if (*rd == 0) {
        bool valid_eof = false;
        {
            std::scoped_lock lock(impl_->mutex);
            const auto& head = impl_->header_parser.Head();
            if (impl_->headers_done &&
                (impl_->opts.method == "HEAD" ||
                 (!head.chunked && !head.content_length.has_value()))) {
                valid_eof = true;
            } else if (impl_->headers_done && head.content_length.has_value() &&
                       impl_->body_received == *head.content_length) {
                valid_eof = true;
            }
        }
        if (valid_eof) {
            Finish({}, false);
        } else {
            Finish(MakeError(ErrorCode::NetworkError, "Unexpected EOF before body end"), false);
        }
        return false;
    }

    const std::span<const std::byte> chunk(impl_->read_buf.data(), *rd);
    if (!impl_->headers_done) {
        auto parsed = impl_->header_parser.Feed(chunk);
        if (!parsed.has_value()) {
            Finish(std::unexpected(parsed.error()), false);
            return false;
        }
        if (parsed->state == HttpResponseParser::State::NeedMore) {
            return true;
        }

        HttpResponseHead head;
        Url cur_url;
        {
            std::scoped_lock lock(impl_->mutex);
            impl_->headers_done = true;
            head = impl_->header_parser.Head();
            cur_url = impl_->current_url;
            const auto sc = head.Header("Set-Cookie");
            if (!sc.empty()) {
                impl_->cookies.AddSetCookie(cur_url, sc);
            }
        }

        if (IsRedirectStatus(head.status_code)) {
            const auto loc = head.Header("Location");
            if (loc.empty() || impl_->redirects_left <= 0) {
                Finish(MakeError(ErrorCode::ProtocolError,
                                 "Too many redirects or missing Location"),
                       false);
                return false;
            }
            auto next_url = cur_url.Resolve(loc);
            if (!next_url.has_value()) {
                Finish(std::unexpected(next_url.error()), false);
                return false;
            }
            {
                std::scoped_lock lock(impl_->mutex);
                --impl_->redirects_left;
                if (!next_url->SameOrigin(cur_url)) {
                    impl_->auth_header.clear();
                }
                impl_->current_url = std::move(*next_url);
                if (impl_->stream) {
                    if (!head.connection_close && head.content_length.value_or(0) == 0 &&
                        !head.chunked) {
                        impl_->pool->Release(impl_->current_key, std::move(impl_->stream));
                    } else {
                        impl_->stream->Close();
                        impl_->stream.reset();
                    }
                }
            }
            BeginAttempt();
            return false;
        }

        if (head.status_code == 401 && !impl_->tried_auth && !impl_->opts.username.empty()) {
            const auto www = head.Header("WWW-Authenticate");
            std::string auth_val;
            if (StartsWithIgnoreCase(www, "Digest ")) {
                auto ch = ParseDigestChallenge(www);
                if (ch.has_value()) {
                    auto built = BuildDigestAuthorization(
                        *ch, impl_->opts.method, cur_url.RequestTarget(), impl_->opts.username,
                        impl_->opts.password, impl_->digest_nc++, "rdmcnonce1");
                    if (built.has_value()) {
                        auth_val = std::move(*built);
                    }
                }
            } else if (StartsWithIgnoreCase(www, "Basic")) {
                auth_val = BuildBasicAuthorization(impl_->opts.username, impl_->opts.password);
            }
            if (!auth_val.empty()) {
                {
                    std::scoped_lock lock(impl_->mutex);
                    impl_->tried_auth = true;
                    impl_->auth_header = std::move(auth_val);
                    if (impl_->stream) {
                        impl_->stream->Close();
                        impl_->stream.reset();
                    }
                }
                BeginAttempt();
                return false;
            }
        }

        if (head.status_code == 407 && !impl_->tried_proxy_auth &&
            !impl_->opts.proxy.username.empty()) {
            {
                std::scoped_lock lock(impl_->mutex);
                impl_->tried_proxy_auth = true;
                impl_->proxy_auth_header =
                    BuildBasicAuthorization(impl_->opts.proxy.username, impl_->opts.proxy.password);
                if (impl_->stream) {
                    impl_->stream->Close();
                    impl_->stream.reset();
                }
            }
            BeginAttempt();
            return false;
        }

        if (impl_->on_headers) {
            const bool keep_going = impl_->on_headers(head, cur_url);
            if (!keep_going) {
                Finish({}, false);
                return false;
            }
        }

        if (impl_->opts.method == "HEAD" || head.status_code == 204 || head.status_code == 304 ||
            (head.content_length.has_value() && *head.content_length == 0 && !head.chunked)) {
            Finish({}, !head.connection_close);
            return false;
        }

        const auto trailing = chunk.subspan(parsed->consumed);
        if (!trailing.empty()) {
            bool done_body = false;
            const FlowDecision f = HandleBodyBytes(trailing, done_body);
            if (done_body) {
                return false;
            }
            if (f == FlowDecision::Pause) {
                Pause();
                return false;
            }
        }
        return true;
    }

    bool done_body = false;
    const FlowDecision f = HandleBodyBytes(chunk, done_body);
    if (done_body) {
        return false;
    }
    if (f == FlowDecision::Pause) {
        Pause();
        return false;
    }
    return true;
}

FlowDecision HttpStreamRequest::HandleBodyBytes(std::span<const std::byte> bytes,
                                                bool& completed_or_failed) {
    completed_or_failed = false;
    HttpResponseHead head;
    {
        std::scoped_lock lock(impl_->mutex);
        head = impl_->header_parser.Head();
    }

    FlowDecision flow = FlowDecision::Continue;
    if (head.chunked) {
        std::vector<std::byte> decoded;
        auto dec = impl_->chunked_decoder.Feed(bytes, [&](std::span<const std::byte> payload) {
            decoded.insert(decoded.end(), payload.begin(), payload.end());
        });
        if (!dec.has_value()) {
            Finish(std::unexpected(dec.error()), false);
            completed_or_failed = true;
            return FlowDecision::Stop;
        }
        if (!decoded.empty() && impl_->on_data) {
            flow = impl_->on_data(decoded);
        }
        if (flow == FlowDecision::Stop) {
            Finish({}, false);
            completed_or_failed = true;
            return FlowDecision::Stop;
        }
        if (dec->finished) {
            Finish({}, !head.connection_close);
            completed_or_failed = true;
            return FlowDecision::Stop;
        }
    } else {
        std::span<const std::byte> accept = bytes;
        bool complete = false;
        {
            std::scoped_lock lock(impl_->mutex);
            if (head.content_length.has_value()) {
                const std::uint64_t rem = *head.content_length > impl_->body_received
                                              ? (*head.content_length - impl_->body_received)
                                              : 0;
                const std::size_t take =
                    static_cast<std::size_t>(std::min<std::uint64_t>(accept.size(), rem));
                accept = accept.subspan(0, take);
                impl_->body_received += take;
                complete = (impl_->body_received >= *head.content_length);
            } else {
                impl_->body_received += accept.size();
            }
        }
        if (!accept.empty() && impl_->on_data) {
            flow = impl_->on_data(accept);
        }
        if (flow == FlowDecision::Stop) {
            Finish({}, false);
            completed_or_failed = true;
            return FlowDecision::Stop;
        }
        if (complete) {
            Finish({}, !head.connection_close);
            completed_or_failed = true;
            return FlowDecision::Stop;
        }
    }

    return flow;
}

void HttpStreamRequest::Pause() noexcept {
    std::scoped_lock lock(impl_->mutex);
    impl_->paused = true;
}

void HttpStreamRequest::Resume() {
    bool should_read = false;
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->paused && !impl_->cancelled && !impl_->finished) {
            impl_->paused = false;
            impl_->last_progress = std::chrono::steady_clock::now();
            should_read = true;
        }
    }
    if (should_read) {
        ReadLoop();
    }
}

void HttpStreamRequest::Cancel() noexcept {
    std::shared_ptr<TransportStream> to_close;
    DoneCallback cb;
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->finished || impl_->cancelled) {
            return;
        }
        impl_->cancelled = true;
        impl_->finished = true;
        impl_->timer_op.cancelled.store(true, std::memory_order_release);
        impl_->pace_op.cancelled.store(true, std::memory_order_release);
        to_close = std::move(impl_->stream);
        cb = std::move(impl_->on_done);
    }
    if (to_close) {
        to_close->Close();
    }
    if (cb) {
        cb(MakeError(ErrorCode::Cancelled, "HTTP request cancelled"));
    }
}

void HttpStreamRequest::Finish(Result<void> res, bool can_pool) {
    std::shared_ptr<TransportStream> stream;
    ConnectionKey key;
    DoneCallback cb;
    {
        std::scoped_lock lock(impl_->mutex);
        if (impl_->finished) {
            return;
        }
        impl_->finished = true;
        impl_->timer_op.cancelled.store(true, std::memory_order_release);
        impl_->pace_op.cancelled.store(true, std::memory_order_release);
        stream = std::move(impl_->stream);
        key = impl_->current_key;
        cb = std::move(impl_->on_done);
    }
    if (stream) {
        if (can_pool && res.has_value()) {
            impl_->pool->Release(key, std::move(stream));
        } else {
            stream->Close();
        }
    }
    if (cb) {
        cb(std::move(res));
    }
}

} // namespace rdm
