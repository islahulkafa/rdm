#include "http/auth.hpp"

#include <cctype>
#include <format>
#include <span>

#include "os/hash_cng.hpp"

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

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) !=
            std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

Result<std::string> DigestHashHex(HashAlgorithm alg, std::string_view text) {
    return CngHash::ComputeHex(alg, std::as_bytes(std::span{text.data(), text.size()}));
}

} // namespace

std::string Base64Encode(std::string_view input) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((input.size() + 2U) / 3U) * 4U);
    for (std::size_t i = 0; i < input.size(); i += 3U) {
        const std::uint32_t b0 = static_cast<unsigned char>(input[i]);
        const std::uint32_t b1 =
            (i + 1U < input.size()) ? static_cast<unsigned char>(input[i + 1U]) : 0U;
        const std::uint32_t b2 =
            (i + 2U < input.size()) ? static_cast<unsigned char>(input[i + 2U]) : 0U;
        const std::uint32_t triple = (b0 << 16U) | (b1 << 8U) | b2;
        out.push_back(kAlphabet[(triple >> 18U) & 0x3FU]);
        out.push_back(kAlphabet[(triple >> 12U) & 0x3FU]);
        out.push_back((i + 1U < input.size()) ? kAlphabet[(triple >> 6U) & 0x3FU] : '=');
        out.push_back((i + 2U < input.size()) ? kAlphabet[triple & 0x3FU] : '=');
    }
    return out;
}

std::string BuildBasicAuthorization(std::string_view username, std::string_view password) {
    return "Basic " + Base64Encode(std::format("{}:{}", username, password));
}

Result<DigestChallenge> ParseDigestChallenge(std::string_view header_value) {
    while (!header_value.empty() && (header_value.front() == ' ' || header_value.front() == '\t')) {
        header_value.remove_prefix(1);
    }
    if (!StartsWithIgnoreCase(header_value, "Digest ")) {
        return MakeError(ErrorCode::ParseError, "Not a Digest auth challenge");
    }
    header_value.remove_prefix(7);

    DigestChallenge out;
    std::size_t pos = 0;
    while (pos < header_value.size()) {
        while (pos < header_value.size() &&
               (header_value[pos] == ' ' || header_value[pos] == '\t' ||
                header_value[pos] == ',')) {
            ++pos;
        }
        if (pos >= header_value.size()) {
            break;
        }
        const std::size_t eq = header_value.find('=', pos);
        if (eq == std::string_view::npos) {
            break;
        }
        std::string_view key = header_value.substr(pos, eq - pos);
        while (!key.empty() && (key.back() == ' ' || key.back() == '\t')) {
            key.remove_suffix(1);
        }
        pos = eq + 1;
        while (pos < header_value.size() &&
               (header_value[pos] == ' ' || header_value[pos] == '\t')) {
            ++pos;
        }

        std::string val;
        if (pos < header_value.size() && header_value[pos] == '"') {
            ++pos;
            while (pos < header_value.size() && header_value[pos] != '"') {
                if (header_value[pos] == '\\' && pos + 1 < header_value.size()) {
                    val.push_back(header_value[++pos]);
                } else {
                    val.push_back(header_value[pos]);
                }
                ++pos;
            }
            if (pos < header_value.size() && header_value[pos] == '"') {
                ++pos;
            }
        } else {
            const std::size_t end = header_value.find(',', pos);
            const std::string_view raw = (end == std::string_view::npos)
                                             ? header_value.substr(pos)
                                             : header_value.substr(pos, end - pos);
            pos = end == std::string_view::npos ? header_value.size() : end;
            val = std::string(raw);
            while (!val.empty() && (val.back() == ' ' || val.back() == '\t')) {
                val.pop_back();
            }
        }

        if (EqualsIgnoreCase(key, "realm")) {
            out.realm = std::move(val);
        } else if (EqualsIgnoreCase(key, "nonce")) {
            out.nonce = std::move(val);
        } else if (EqualsIgnoreCase(key, "opaque")) {
            out.opaque = std::move(val);
        } else if (EqualsIgnoreCase(key, "qop")) {
            out.qop = std::move(val);
        } else if (EqualsIgnoreCase(key, "algorithm")) {
            out.algorithm = std::move(val);
        }
    }

    if (out.nonce.empty()) {
        return MakeError(ErrorCode::ParseError, "Digest challenge missing nonce");
    }
    return out;
}

Result<std::string> BuildDigestAuthorization(
    const DigestChallenge& challenge, std::string_view method, std::string_view digest_uri,
    std::string_view username, std::string_view password, std::uint32_t nc,
    std::string_view cnonce) {
    HashAlgorithm alg = HashAlgorithm::Md5;
    bool is_sess = false;
    if (EqualsIgnoreCase(challenge.algorithm, "SHA-256")) {
        alg = HashAlgorithm::Sha256;
    } else if (EqualsIgnoreCase(challenge.algorithm, "SHA-256-sess")) {
        alg = HashAlgorithm::Sha256;
        is_sess = true;
    } else if (EqualsIgnoreCase(challenge.algorithm, "MD5-sess")) {
        alg = HashAlgorithm::Md5;
        is_sess = true;
    } else if (!challenge.algorithm.empty() && !EqualsIgnoreCase(challenge.algorithm, "MD5")) {
        return MakeError(ErrorCode::ProtocolError, "Unsupported Digest algorithm");
    }

    auto ha1_res = DigestHashHex(alg, std::format("{}:{}:{}", username, challenge.realm, password));
    if (!ha1_res.has_value()) {
        return std::unexpected(ha1_res.error());
    }
    std::string ha1 = std::move(*ha1_res);
    if (is_sess) {
        auto sess = DigestHashHex(alg, std::format("{}:{}:{}", ha1, challenge.nonce, cnonce));
        if (!sess.has_value()) {
            return std::unexpected(sess.error());
        }
        ha1 = std::move(*sess);
    }

    auto ha2_res = DigestHashHex(alg, std::format("{}:{}", method, digest_uri));
    if (!ha2_res.has_value()) {
        return std::unexpected(ha2_res.error());
    }

    const bool has_auth_qop = challenge.qop.find("auth") != std::string::npos;
    const std::string nc_str = std::format("{:08x}", nc);

    std::string response_input;
    if (has_auth_qop) {
        response_input =
            std::format("{}:{}:{}:{}:auth:{}", ha1, challenge.nonce, nc_str, cnonce, *ha2_res);
    } else {
        response_input = std::format("{}:{}:{}", ha1, challenge.nonce, *ha2_res);
    }
    auto resp_res = DigestHashHex(alg, response_input);
    if (!resp_res.has_value()) {
        return std::unexpected(resp_res.error());
    }

    std::string out = std::format(
        "Digest username=\"{}\", realm=\"{}\", nonce=\"{}\", uri=\"{}\", algorithm={}, response=\"{}\"",
        username, challenge.realm, challenge.nonce, digest_uri,
        challenge.algorithm.empty() ? "MD5" : challenge.algorithm, *resp_res);
    if (has_auth_qop) {
        out += std::format(", qop=auth, nc={}, cnonce=\"{}\"", nc_str, cnonce);
    }
    if (!challenge.opaque.empty()) {
        out += std::format(", opaque=\"{}\"", challenge.opaque);
    }
    return out;
}

} // namespace rdm
