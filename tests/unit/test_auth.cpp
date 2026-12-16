#include <gtest/gtest.h>

#include "http/auth.hpp"

TEST(AuthTest, BuildsBasicAuthorizationHeader) {
    EXPECT_EQ(rdm::BuildBasicAuthorization("Aladdin", "open sesame"),
              "Basic QWxhZGRpbjpvcGVuIHNlc2FtZQ==");
}

TEST(AuthTest, ComputesRfc7616Sha256DigestAuthorization) {
    // RFC 7616 Section 3.9.1 test parameters
    const std::string header =
        R"(Digest realm="http-auth@example.org", qop="auth", algorithm=SHA-256, )"
        R"(nonce="7ypf/xlj9XXwfDPEoM4URrv/xwf94BcCAzFZH4GiTo0v", )"
        R"(opaque="FQhe/qaU925kfnzjCev0ciny7QMkPqMAFRtzCUYo5tdS")";

    auto challenge = rdm::ParseDigestChallenge(header);
    ASSERT_TRUE(challenge.has_value()) << challenge.error().ToString();

    auto auth = rdm::BuildDigestAuthorization(
        *challenge, "GET", "/dir/index.html", "Mufasa", "Circle of Life", 1,
        "f2/wE4q74E6zIJEtWaHKaf5wv/H5QzzpXusqGemxURZJ");
    ASSERT_TRUE(auth.has_value()) << auth.error().ToString();
    EXPECT_NE(auth->find("algorithm=SHA-256"), std::string::npos);
    EXPECT_NE(auth->find("nc=00000001"), std::string::npos);
    EXPECT_NE(auth->find("response=\"753927fa0e85d155564e2e272a28d1802ca10daf4496794697cf8db5856cb6c1\""),
              std::string::npos);
}
