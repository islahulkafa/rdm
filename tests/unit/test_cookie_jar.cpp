#include <gtest/gtest.h>

#include "http/cookie_jar.hpp"
#include "http/url.hpp"

namespace {

TEST(CookieJarTest, UserCookieHeaderRequiresInitialOriginFlag) {
    const auto initial = rdm::Url::Parse("https://example.test/start");
    const auto redirect = rdm::Url::Parse("https://other.test/next");
    ASSERT_TRUE(initial.has_value());
    ASSERT_TRUE(redirect.has_value());

    rdm::CookieJar jar;
    jar.SetUserCookies("sample=abc; language=en");
    EXPECT_EQ(jar.HeaderFor(*initial, true), "sample=abc; language=en");
    EXPECT_TRUE(jar.HeaderFor(*initial, false).empty());
    EXPECT_TRUE(jar.HeaderFor(*redirect, false).empty());
}

TEST(CookieJarTest, DomainAttributeMatchesParentAndSubdomains) {
    const auto origin = rdm::Url::Parse("https://www.example.test/");
    const auto parent = rdm::Url::Parse("https://example.test/");
    const auto subdomain = rdm::Url::Parse("https://cdn.example.test/");
    const auto unrelated = rdm::Url::Parse("https://other.test/");
    ASSERT_TRUE(origin.has_value());
    ASSERT_TRUE(parent.has_value());
    ASSERT_TRUE(subdomain.has_value());
    ASSERT_TRUE(unrelated.has_value());

    rdm::CookieJar jar;
    jar.AddSetCookie(*origin, " theme = light ; DoMaIn = .Example.Test ");
    EXPECT_EQ(jar.HeaderFor(*parent, false), "theme=light");
    EXPECT_EQ(jar.HeaderFor(*subdomain, false), "theme=light");
    EXPECT_TRUE(jar.HeaderFor(*unrelated, false).empty());
}

TEST(CookieJarTest, SendsPathScopedCookieOnlyUnderMatchingPath) {
    const auto origin = rdm::Url::Parse("https://example.test/downloads/start");
    const auto nested = rdm::Url::Parse("https://example.test/downloads/releases/file");
    const auto outside = rdm::Url::Parse("https://example.test/public/file");
    ASSERT_TRUE(origin.has_value());
    ASSERT_TRUE(nested.has_value());
    ASSERT_TRUE(outside.has_value());

    rdm::CookieJar jar;
    jar.AddSetCookie(*origin, "view=compact; Path=/downloads/");
    EXPECT_EQ(jar.HeaderFor(*nested, false), "view=compact");
    EXPECT_TRUE(jar.HeaderFor(*outside, false).empty());
}

TEST(CookieJarTest, WithholdsSecureCookiesOnHttp) {
    const auto https = rdm::Url::Parse("https://example.test/");
    const auto http = rdm::Url::Parse("http://example.test/");
    ASSERT_TRUE(https.has_value());
    ASSERT_TRUE(http.has_value());

    rdm::CookieJar jar;
    jar.AddSetCookie(*https, "theme=dark; Secure");
    jar.AddSetCookie(*https, "language=en");
    EXPECT_EQ(jar.HeaderFor(*https, false), "theme=dark; language=en");
    EXPECT_EQ(jar.HeaderFor(*http, false), "language=en");
}

TEST(CookieJarTest, OverwritesMatchingCookieAndJoinsRemainingCookies) {
    const auto origin = rdm::Url::Parse("https://example.test/downloads/file");
    ASSERT_TRUE(origin.has_value());

    rdm::CookieJar jar;
    jar.SetUserCookies("sample=abc");
    jar.AddSetCookie(*origin, "theme=dark; Path=/downloads/");
    jar.AddSetCookie(*origin, "language=en");
    jar.AddSetCookie(*origin, "theme=light; Path=/downloads/");
    EXPECT_EQ(jar.HeaderFor(*origin, true), "sample=abc; theme=light; language=en");
    EXPECT_EQ(jar.HeaderFor(*origin, false), "theme=light; language=en");
}

} // namespace
