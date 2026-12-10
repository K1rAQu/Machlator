// GoogleTest tests of runtime/frameworks/host_net_util.cpp (run by run_host_net_test.py, which writes the test
// certificates into MLR_HOST_NET_DIR: made by Python's cryptography package for this test, nobody's real keys).

#include <gtest/gtest.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "frameworks/host_net_util.hpp"

using namespace machlator::frameworks::net;

namespace {

std::vector<uint8_t> read_file(const std::string& name) {
    const char* dir = std::getenv("MLR_HOST_NET_DIR");
    if (!dir) return {};
    std::ifstream f(std::string(dir) + "/" + name, std::ios::binary);
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

void expect_key(const std::string& stem, KeyAlg alg, int bits) {
    const auto der = read_file(stem + ".der");
    const auto key = read_file(stem + ".key");
    const auto spki = read_file(stem + ".spki");
    ASSERT_FALSE(der.empty()) << stem << ".der missing (run through run_host_net_test.py)";
    const auto k = certificate_key(der.data(), der.size());
    ASSERT_TRUE(k.has_value()) << stem;
    EXPECT_EQ(k->alg, alg) << stem;
    EXPECT_EQ(k->bits, bits) << stem;
    EXPECT_EQ(k->key, key) << stem;
    EXPECT_EQ(k->spki, spki) << stem;
}

}  // namespace

TEST(CertificateKey, Rsa2048) { expect_key("rsa2048", KeyAlg::kRsa, 2048); }
TEST(CertificateKey, Rsa3072) { expect_key("rsa3072", KeyAlg::kRsa, 3072); }
TEST(CertificateKey, EcP256) { expect_key("ec256", KeyAlg::kEc, 256); }
TEST(CertificateKey, EcP384) { expect_key("ec384", KeyAlg::kEc, 384); }

// SecCertificateCopyValues' validity dates (CFAbsoluteTime), against the dates the script put in each certificate.
TEST(CertificateValidity, MatchesTheBuilder) {
    for (const char* stem : {"rsa2048", "rsa3072", "ec256", "ec384"}) {
        const auto der = read_file(std::string(stem) + ".der");
        const auto txt = read_file(std::string(stem) + ".validity");
        ASSERT_FALSE(der.empty() || txt.empty()) << stem;
        long long want_nb = 0, want_na = 0;
        ASSERT_EQ(std::sscanf(std::string(txt.begin(), txt.end()).c_str(), "%lld %lld", &want_nb, &want_na), 2);
        double nb = 0, na = 0;
        ASSERT_TRUE(certificate_validity(der.data(), der.size(), nb, na)) << stem;
        EXPECT_EQ(static_cast<long long>(nb), want_nb) << stem;
        EXPECT_EQ(static_cast<long long>(na), want_na) << stem;
    }
    const std::vector<uint8_t> junk(64, 0x30);
    double a = 0, b = 0;
    EXPECT_FALSE(certificate_validity(junk.data(), junk.size(), a, b));
}

// SecCertificateCopyValues' issuer / subject names: the test certificates are self-signed with one CN each.
TEST(CertificateNames, SelfSignedCommonName) {
    const auto der = read_file("ec256.der");
    ASSERT_FALSE(der.empty());
    NameAttrs issuer, subject;
    ASSERT_TRUE(certificate_names(der.data(), der.size(), issuer, subject));
    ASSERT_EQ(subject.size(), 1u);
    EXPECT_EQ(subject[0].first, "2.5.4.3");
    EXPECT_EQ(subject[0].second, "machlator test ec256");
    EXPECT_EQ(issuer, subject);
    const std::vector<uint8_t> junk(64, 0x30);
    EXPECT_FALSE(certificate_names(junk.data(), junk.size(), issuer, subject));
}

TEST(CertificateKey, RejectsGarbage) {
    const std::vector<uint8_t> junk(64, 0x30);
    EXPECT_FALSE(certificate_key(junk.data(), junk.size()).has_value());
    EXPECT_FALSE(certificate_key(nullptr, 0).has_value());
    auto der = read_file("rsa2048.der");
    ASSERT_GT(der.size(), 100u);
    der.resize(der.size() / 2);  // cut in the middle
    EXPECT_FALSE(certificate_key(der.data(), der.size()).has_value());
}

TEST(Headers, Canonical) {
    EXPECT_EQ(canonical_header_name("content-type"), "Content-Type");
    EXPECT_EQ(canonical_header_name("X-EPIC-CORRELATION-ID"), "X-Epic-Correlation-Id");
    EXPECT_EQ(canonical_header_name("etag"), "Etag");
    EXPECT_TRUE(header_name_equal("Content-Length", "content-length"));
    EXPECT_FALSE(header_name_equal("Content-Length", "Content-Lengths"));
}

TEST(Urls, ForLogDropsSecrets) {
    EXPECT_EQ(url_for_log("https://user:pw@api.epicgames.dev/auth/v1/oauth/token?code=SECRET#x"),
              "https://api.epicgames.dev/auth/v1/oauth/token");
    EXPECT_EQ(url_for_log("https://example.com:8443?x=1"), "https://example.com:8443");
    EXPECT_EQ(url_for_log("/local/path?q"), "/local/path");
}

TEST(Urls, Host) {
    EXPECT_EQ(url_host("https://API.EpicGames.dev/x"), "api.epicgames.dev");
    EXPECT_EQ(url_host("http://u@h.example:80/"), "h.example");
    EXPECT_EQ(url_host("https://[2001:db8::1]:443/p"), "2001:db8::1");
    EXPECT_EQ(url_host("no-scheme/path"), "");
}

TEST(Keychain, RoundTrip) {
    std::vector<KeychainItem> items(2);
    items[0].service = "EOS";
    items[0].account = "persistent auth";
    items[0].label = "refresh";
    items[0].data = {1, 2, 3, 0, 255};
    items[1].service = "other";
    const auto bytes = encode_keychain(items);
    std::vector<KeychainItem> back;
    ASSERT_TRUE(decode_keychain(bytes, back));
    ASSERT_EQ(back.size(), 2u);
    EXPECT_EQ(back[0].service, "EOS");
    EXPECT_EQ(back[0].account, "persistent auth");
    EXPECT_EQ(back[0].label, "refresh");
    EXPECT_EQ(back[0].data, items[0].data);
    EXPECT_TRUE(back[1].data.empty());
}

TEST(Keychain, RejectsDamage) {
    std::vector<KeychainItem> items(1);
    items[0].service = "s";
    items[0].data = {9, 9, 9};
    auto bytes = encode_keychain(items);
    std::vector<KeychainItem> back;
    auto cut = bytes;
    cut.pop_back();
    EXPECT_FALSE(decode_keychain(cut, back));
    EXPECT_TRUE(back.empty());
    auto longer = bytes;
    longer.push_back(0);
    EXPECT_FALSE(decode_keychain(longer, back));
    auto bad = bytes;
    bad[0] = 'X';
    EXPECT_FALSE(decode_keychain(bad, back));
    EXPECT_FALSE(decode_keychain({}, back));
}

namespace {
std::string pem_of(const std::vector<uint8_t>& der) {
    static const char* kB64 = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string b;
    for (size_t i = 0; i < der.size(); i += 3) {
        const uint32_t v = (uint32_t(der[i]) << 16) | (i + 1 < der.size() ? uint32_t(der[i + 1]) << 8 : 0) |
                           (i + 2 < der.size() ? der[i + 2] : 0);
        b += kB64[(v >> 18) & 63];
        b += kB64[(v >> 12) & 63];
        b += i + 1 < der.size() ? kB64[(v >> 6) & 63] : '=';
        b += i + 2 < der.size() ? kB64[v & 63] : '=';
    }
    std::string out = "-----BEGIN CERTIFICATE-----\n";
    for (size_t i = 0; i < b.size(); i += 64) out += b.substr(i, 64) + "\n";
    return out + "-----END CERTIFICATE-----\n";
}
}  // namespace

// Android's root store files (/system/etc/security/cacerts/*.0): a PEM block, then a text dump of the certificate.
TEST(RootStore, PemCertificates) {
    const auto a = read_file("rsa2048.der");
    const auto b = read_file("ec256.der");
    ASSERT_FALSE(a.empty());
    const std::string text = pem_of(a) + "Certificate:\n    Data:\n        Version: 3 (0x2)\n" + pem_of(b) +
                             "-----BEGIN CERTIFICATE-----\n#not base64#\n-----END CERTIFICATE-----\n";
    const auto certs = pem_certificates(text);
    ASSERT_EQ(certs.size(), 2u);
    EXPECT_EQ(certs[0], a);
    EXPECT_EQ(certs[1], b);
    EXPECT_TRUE(pem_certificates("no certificate here").empty());
}
