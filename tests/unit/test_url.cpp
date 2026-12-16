#include <gtest/gtest.h>

#include "http/url.hpp"

TEST(UrlTest, ParsesHttpHttpsIpv6AndDefaultPorts) {
    auto u1 = rdm::Url::Parse("HTTPS://User:Pass@Example.COM/path/to/file.zip?a=1#frag");
    ASSERT_TRUE(u1.has_value()) << u1.error().ToString();
    EXPECT_EQ(u1->scheme, "https");
    EXPECT_EQ(u1->host, "example.com");
    EXPECT_EQ(u1->port, 443);
    EXPECT_EQ(u1->EffectivePort(), 443);
    EXPECT_EQ(u1->username, "User");
    EXPECT_EQ(u1->password, "Pass");
    EXPECT_EQ(u1->RequestTarget(), "/path/to/file.zip?a=1");

    auto u2 = rdm::Url::Parse("http://[::1]:8080/test");
    ASSERT_TRUE(u2.has_value()) << u2.error().ToString();
    EXPECT_EQ(u2->host, "::1");
    EXPECT_EQ(u2->port, 8080);
    EXPECT_EQ(u2->HostHeader(), "[::1]:8080");
}

TEST(UrlTest, ConvertsInternationalizedDomainToPunycode) {
    auto u = rdm::Url::Parse("https://b\xC3\xBC" "cher.example/index.html");
    ASSERT_TRUE(u.has_value()) << u.error().ToString();
    EXPECT_EQ(u->ascii_host, "xn--bcher-kva.example");
}

TEST(UrlTest, ResolvesRelativeRedirectsAndDetectsOriginChange) {
    auto base = rdm::Url::Parse("https://cdn.example.com/a/b/c.iso").value();
    auto rel = base.Resolve("../other.iso?dl=1");
    ASSERT_TRUE(rel.has_value());
    EXPECT_EQ(rel->Canonical(), "https://cdn.example.com/a/other.iso?dl=1");
    EXPECT_TRUE(base.SameOrigin(*rel));

    auto other = base.Resolve("https://mirror.example.org/other.iso");
    ASSERT_TRUE(other.has_value());
    EXPECT_FALSE(base.SameOrigin(*other));
}

TEST(UrlTest, RejectsUnsupportedSchemesAndMalformedUrls) {
    EXPECT_FALSE(rdm::Url::Parse("ftp://example.com/file").has_value());
    EXPECT_FALSE(rdm::Url::Parse("http://").has_value());
    EXPECT_FALSE(rdm::Url::Parse("http://example.com:99999/").has_value());
}
