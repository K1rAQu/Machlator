// CommonCrypto digests (runtime/darwin/darwin_commoncrypto.cpp) against the published test vectors (RFC 1320,
// RFC 1321, FIPS 180-4 examples). Runner: tests/test_darwin/run_commoncrypto_test.py (on the PC with zig, or on the
// phone).

#include <gtest/gtest.h>

#include <cstdio>
#include <string>
#include <vector>

#include "darwin/darwin_commoncrypto.hpp"

namespace cc = machlator::darwin::cc;

namespace {

std::string hex(const uint8_t* p, size_t n) {
    std::string s;
    char b[3];
    for (size_t i = 0; i < n; ++i) {
        std::snprintf(b, sizeof(b), "%02x", p[i]);
        s += b;
    }
    return s;
}

using OneShot = uint8_t* (*)(const void*, uint32_t, uint8_t*);
std::string one(OneShot f, const std::string& in, size_t len) {
    uint8_t md[64];
    f(in.data(), static_cast<uint32_t>(in.size()), md);
    return hex(md, len);
}

// Init / Update in pieces of `step` bytes / Final, in a context of Apple's size with a guard after it.
template <size_t CtxSize>
std::string pieces(int (*init)(void*), int (*update)(void*, const void*, uint32_t), int (*fin)(uint8_t*, void*),
                   const std::string& in, size_t step, size_t len) {
    std::vector<uint8_t> ctx(CtxSize + 16, 0xAB);
    init(ctx.data());
    for (size_t i = 0; i < in.size(); i += step) {
        update(ctx.data(), in.data() + i, static_cast<uint32_t>(std::min(step, in.size() - i)));
    }
    uint8_t md[64];
    fin(md, ctx.data());
    for (size_t i = CtxSize; i < ctx.size(); ++i) EXPECT_EQ(ctx[i], 0xAB) << "context overflow at " << i;
    return hex(md, len);
}

const std::string kAbc = "abc";
const std::string kTwoBlocks = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
const std::string kMillionA(1000000, 'a');

}  // namespace

TEST(CommonCrypto, Md4) {
    EXPECT_EQ(one(cc::md4, "", 16), "31d6cfe0d16ae931b73c59d7e0c089c0");
    EXPECT_EQ(one(cc::md4, kAbc, 16), "a448017aaf21d8525fc10ae87aa6729d");
    EXPECT_EQ(one(cc::md4, "message digest", 16), "d9130a8164549fe818874806e1c7014b");
    EXPECT_EQ((pieces<92>(cc::md4_init, cc::md4_update, cc::md4_final, kMillionA, 997, 16)), one(cc::md4, kMillionA, 16));
}

TEST(CommonCrypto, Md5) {
    EXPECT_EQ(one(cc::md5, "", 16), "d41d8cd98f00b204e9800998ecf8427e");
    EXPECT_EQ(one(cc::md5, kAbc, 16), "900150983cd24fb0d6963f7d28e17f72");
    EXPECT_EQ(one(cc::md5, kMillionA, 16), "7707d6ae4e027c70eea2a935c2296f21");
    EXPECT_EQ((pieces<92>(cc::md5_init, cc::md5_update, cc::md5_final, kMillionA, 63, 16)), "7707d6ae4e027c70eea2a935c2296f21");
}

TEST(CommonCrypto, Sha1) {
    EXPECT_EQ(one(cc::sha1, kAbc, 20), "a9993e364706816aba3e25717850c26c9cd0d89d");
    EXPECT_EQ(one(cc::sha1, kTwoBlocks, 20), "84983e441c3bd26ebaae4aa1f95129e5e54670f1");
    EXPECT_EQ((pieces<96>(cc::sha1_init, cc::sha1_update, cc::sha1_final, kMillionA, 1000, 20)),
              "34aa973cd4c4daa4f61eeb2bdbad27316534016f");
}

TEST(CommonCrypto, Sha224And256) {
    EXPECT_EQ(one(cc::sha224, kAbc, 28), "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7");
    EXPECT_EQ(one(cc::sha256, kAbc, 32), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    EXPECT_EQ(one(cc::sha256, kTwoBlocks, 32), "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    EXPECT_EQ((pieces<104>(cc::sha256_init, cc::sha256_update, cc::sha256_final, kMillionA, 65, 32)),
              "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    EXPECT_EQ((pieces<104>(cc::sha224_init, cc::sha256_update, cc::sha224_final, kAbc, 1, 28)),
              "23097d223405d8228642a477bda255b32aadbce4bda0b3f7e36c9da7");
}

TEST(CommonCrypto, Sha384And512) {
    EXPECT_EQ(one(cc::sha384, kAbc, 48),
              "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
    EXPECT_EQ(one(cc::sha512, kAbc, 64),
              "ddaf35a193617abacc417349ae20413112e6fa4e89a97ea20a9eeee64b55d39a2192992a274fc1a836ba3c23a3feebbd454d4423643ce80e2a9ac94fa54ca49f");
    EXPECT_EQ((pieces<208>(cc::sha512_init, cc::sha512_update, cc::sha512_final, kMillionA, 129, 64)),
              "e718483d0ce769644e2e42c7bc15b4638e1f98b13b2044285632a803afa973ebde0ff244877ea60a4cb0432ce577c31beb009c5c2c49aa2e4eadb217ad8cc09b");
    EXPECT_EQ((pieces<208>(cc::sha384_init, cc::sha512_update, cc::sha384_final, kAbc, 2, 48)),
              "cb00753f45a35e8bb5a03d699ac65007272c32ab0eded1631a8b605a43ff5bed8086072ba1e7cc2358baeca134c825a7");
}
