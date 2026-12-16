// TrustStore and Context: loading certificates and keys, and rejecting bad ones.

#include <degitx/core/platform.hpp>
#include <degitx/tls/context.hpp>
#include <degitx/tls/trust_store.hpp>

#include <gtest/gtest.h>

#include <cstddef>
#include <span>
#include <string>

#include "tls/certificates.hpp"

namespace degitx::tls {
namespace {

std::span<const std::byte> bytes(const std::string& text) {
    return std::as_bytes(std::span{text.data(), text.size()});
}

TEST(TrustStoreTest, ReadsEveryCertificateOfAPemText) {
    const test::Issued ca = test::make_ca("one");
    const test::Issued other = test::make_ca("two");
    const Result<TrustStore> store = TrustStore::from_pem(
        "comment before\n" + ca.certificate_pem + "between\n" + other.certificate_pem + "after");
    ASSERT_TRUE(store.has_value()) << store.error().message();
    EXPECT_EQ(store->size(), 2U);
}

TEST(TrustStoreTest, RejectsTextWithoutCertificates) {
    const Result<TrustStore> store = TrustStore::from_pem("nothing to see here");
    ASSERT_FALSE(store.has_value());
    EXPECT_EQ(store.error(), Errc::parse_error);
    EXPECT_FALSE(TrustStore::from_pem("").has_value());
}

TEST(TrustStoreTest, AMalformedBlockAddsNothing) {
    const test::Issued ca = test::make_ca("ca");
    TrustStore store = TrustStore::from_pem(ca.certificate_pem).value();
    std::string broken = ca.certificate_pem;
    broken[broken.size() / 2] = '!'; // not base64
    const Status status = store.add_pem(ca.certificate_pem + broken);
    ASSERT_FALSE(status.has_value());
    EXPECT_EQ(status.error(), Errc::parse_error);
    EXPECT_EQ(store.size(), 1U);
}

TEST(TrustStoreTest, ReadsDer) {
    const test::Issued ca = test::make_ca("ca");
    TrustStore store;
    EXPECT_TRUE(store.empty());
    ASSERT_TRUE(store.add_der(bytes(ca.der)).has_value());
    EXPECT_EQ(store.size(), 1U);
    const Status bad = store.add_der(bytes(ca.der.substr(0, ca.der.size() - 10)));
    ASSERT_FALSE(bad.has_value());
    EXPECT_EQ(bad.error(), Errc::parse_error);
    EXPECT_EQ(store.size(), 1U);
}

TEST(TrustStoreTest, CopiesShareTheCertificates) {
    const test::Issued ca = test::make_ca("ca");
    TrustStore copy;
    {
        const TrustStore original = TrustStore::from_pem(ca.certificate_pem).value();
        copy = original;
        TrustStore moved = TrustStore(original);
        EXPECT_EQ(moved.size(), 1U);
    }
    ASSERT_EQ(copy.size(), 1U);
    EXPECT_TRUE(Context::client({.trust = &copy}).has_value());
}

TEST(TrustStoreTest, LoadsTheSystemRoots) {
    const Result<TrustStore> store = TrustStore::system();
    if constexpr (DEGITX_OS_IOS == 1) {
        // iOS has no API that lists its roots (platform/system_roots_apple.cpp).
        ASSERT_FALSE(store.has_value());
        EXPECT_EQ(store.error().code(), Errc::unsupported);
        EXPECT_EQ(Context::client().error().code(), Errc::unsupported);
        return;
    }
    ASSERT_TRUE(store.has_value()) << store.error().message();
    // Every system ships dozens; a handful would mean most failed to parse.
    EXPECT_GT(store->size(), 20U);
    EXPECT_TRUE(Context::client().has_value());
}

TEST(ContextTest, ServerNeedsAMatchingKey) {
    const test::Issued ca = test::make_ca("ca");
    const test::Issued leaf = test::make_leaf(ca, {.dns_names = {"localhost"}});
    const test::Issued other = test::make_leaf(ca, {.dns_names = {"other"}});

    const Result<Context> good = Context::server(
        {.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = leaf.key_pem});
    ASSERT_TRUE(good.has_value()) << good.error().message();
    EXPECT_TRUE(good->is_server());

    const Result<Context> mismatched = Context::server(
        {.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = other.key_pem});
    ASSERT_FALSE(mismatched.has_value());
    EXPECT_EQ(mismatched.error(), Errc::invalid_argument);

    const Result<Context> no_certificate =
        Context::server({.certificate_chain_pem = "junk", .private_key_pem = leaf.key_pem});
    ASSERT_FALSE(no_certificate.has_value());
    EXPECT_EQ(no_certificate.error(), Errc::parse_error);

    const Result<Context> no_key =
        Context::server({.certificate_chain_pem = leaf.certificate_pem, .private_key_pem = "junk"});
    ASSERT_FALSE(no_key.has_value());
    EXPECT_EQ(no_key.error(), Errc::parse_error);
}

TEST(ContextTest, ServerAcceptsAChain) {
    const test::Issued ca = test::make_ca("ca");
    const test::Issued leaf = test::make_leaf(ca, {.dns_names = {"localhost"}});
    const Result<Context> context =
        Context::server({.certificate_chain_pem = leaf.certificate_pem + ca.certificate_pem,
                         .private_key_pem = leaf.key_pem});
    EXPECT_TRUE(context.has_value()) << context.error().message();
}

TEST(ContextTest, RejectsBadOptions) {
    const TrustStore empty;
    const Result<Context> no_roots = Context::client({.trust = &empty});
    ASSERT_FALSE(no_roots.has_value());
    EXPECT_EQ(no_roots.error(), Errc::invalid_argument);

    const test::Issued ca = test::make_ca("ca");
    const TrustStore roots = TrustStore::from_pem(ca.certificate_pem).value();
    const Result<Context> empty_name = Context::client({.trust = &roots, .alpn = {"h2", ""}});
    ASSERT_FALSE(empty_name.has_value());
    EXPECT_EQ(empty_name.error(), Errc::invalid_argument);
    const Result<Context> long_name =
        Context::client({.trust = &roots, .alpn = {std::string(256, 'x')}});
    ASSERT_FALSE(long_name.has_value());
    EXPECT_EQ(long_name.error(), Errc::invalid_argument);

    // Verification off needs no roots at all.
    const Result<Context> unverified = Context::client({.verify_peer = false});
    ASSERT_TRUE(unverified.has_value());
    EXPECT_FALSE(unverified->is_server());
}

} // namespace
} // namespace degitx::tls
