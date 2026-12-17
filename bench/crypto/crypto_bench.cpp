// degitx::crypto costs.
//
//   sha1 / sha256 / sha512   one-shot hash of 64 B, 1 KiB and 64 KiB: per-message overhead
//                            and bulk throughput (SHA-1 and SHA-256 with the SHA instructions
//                            where the CPU has them);
//   sha1_portable /          the portable compression function over 64 KiB: what a CPU without
//   sha256_portable          the instructions gets;
//   cng_*                    the same through Windows CNG (BCryptHash), which uses the SHA
//                            instructions where the CPU has them: the baseline on Windows;
//   hmac_sha256              tag of a 64-byte message with a fresh key (key setup included),
//                            and with a reused keyed object;
//   hkdf_sha256              extract + expand of one 32-byte key (the Noise/TLS 1.3 pattern);
//   constant_time_equal      32-byte tags;
//   blake2s / blake2b        one-shot hash of 64 B, 1 KiB and 64 KiB;
//   chacha20                 the cipher with the vector kernel this machine uses (the label
//                            names it), from key setup; chacha20_portable: the scalar code;
//   poly1305                 one-shot tag; poly1305_radix64 / _radix26: each arithmetic over
//                            64 KiB, whichever this machine uses (64-bit words on x64);
//   chacha20_poly1305_seal / in place (seal) and into another buffer (open), with key schedule
//   chacha20_poly1305_open   and Poly1305 key per message: what one transport message costs;
//   x25519                   one scalar multiplication (a Diffie-Hellman or a public key);
//                            x25519_radix51 / _radix25: each field representation (51-bit limbs
//                            on x64).

#include <degitx/crypto/crypto.hpp>

#include <benchmark/benchmark.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#if defined(_WIN32)
// Order matters (bcrypt needs windows first): keep clang-format from sorting.
// clang-format off
#include <windows.h>
#include <bcrypt.h>
// clang-format on
#endif

namespace degitx::crypto {
namespace {

std::vector<std::byte> make_input(std::size_t size) {
    std::vector<std::byte> data(size);
    for (std::size_t i = 0; i < size; ++i) {
        data[i] = static_cast<std::byte>((i * 131) + 7);
    }
    return data;
}

template <class Hash>
void BM_hash(benchmark::State& state) {
    const std::vector<std::byte> input = make_input(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        auto digest = Hash::hash(input);
        benchmark::DoNotOptimize(digest);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_hash<Sha1>)->Name("sha1")->Arg(64)->Arg(1024)->Arg(64 * 1024);
BENCHMARK(BM_hash<Sha256>)->Name("sha256")->Arg(64)->Arg(1024)->Arg(64 * 1024);
BENCHMARK(BM_hash<Sha512>)->Name("sha512")->Arg(64)->Arg(1024)->Arg(64 * 1024);

template <std::size_t N>
using CompressFunction = void (*)(std::array<std::uint32_t, N>&,
                                  std::span<const std::byte>) noexcept;

template <std::size_t N, CompressFunction<N> Compress>
void BM_compress(benchmark::State& state) {
    const std::vector<std::byte> input = make_input(static_cast<std::size_t>(state.range(0)));
    std::array<std::uint32_t, N> words{};
    for (auto _ : state) {
        Compress(words, input);
        benchmark::DoNotOptimize(words);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_compress<5, &detail::sha1_compress_portable>)->Name("sha1_portable")->Arg(64 * 1024);
BENCHMARK(BM_compress<8, &detail::sha256_compress_portable>)
    ->Name("sha256_portable")
    ->Arg(64 * 1024);

#if defined(_WIN32)
// NOLINTBEGIN(cppcoreguidelines-pro-type-cstyle-cast, performance-no-int-to-ptr)
void cng_hash(benchmark::State& state, BCRYPT_ALG_HANDLE algorithm, std::size_t digest_size) {
    std::vector<std::byte> input = make_input(static_cast<std::size_t>(state.range(0)));
    std::array<std::byte, 64> digest{};
    for (auto _ : state) {
        const NTSTATUS status =
            ::BCryptHash(algorithm, nullptr, 0, reinterpret_cast<PUCHAR>(input.data()),
                         static_cast<ULONG>(input.size()), reinterpret_cast<PUCHAR>(digest.data()),
                         static_cast<ULONG>(digest_size));
        if (status != 0) {
            state.SkipWithError("BCryptHash failed");
            break;
        }
        benchmark::DoNotOptimize(digest);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
void BM_cng_sha1(benchmark::State& state) {
    cng_hash(state, BCRYPT_SHA1_ALG_HANDLE, Sha1::kDigestSize);
}
void BM_cng_sha256(benchmark::State& state) {
    cng_hash(state, BCRYPT_SHA256_ALG_HANDLE, Sha256::kDigestSize);
}
void BM_cng_sha512(benchmark::State& state) {
    cng_hash(state, BCRYPT_SHA512_ALG_HANDLE, Sha512::kDigestSize);
}
// NOLINTEND(cppcoreguidelines-pro-type-cstyle-cast, performance-no-int-to-ptr)
BENCHMARK(BM_cng_sha1)->Name("cng_sha1")->Arg(64)->Arg(1024)->Arg(64 * 1024);
BENCHMARK(BM_cng_sha256)->Name("cng_sha256")->Arg(64)->Arg(1024)->Arg(64 * 1024);
BENCHMARK(BM_cng_sha512)->Name("cng_sha512")->Arg(64)->Arg(1024)->Arg(64 * 1024);
#endif

void BM_hmac_sha256(benchmark::State& state) {
    const std::vector<std::byte> key = make_input(32);
    const std::vector<std::byte> message = make_input(64);
    for (auto _ : state) {
        auto tag = Hmac<Sha256>::compute(key, message);
        benchmark::DoNotOptimize(tag);
    }
}
BENCHMARK(BM_hmac_sha256);

void BM_hmac_sha256_reused_key(benchmark::State& state) {
    const std::vector<std::byte> message = make_input(64);
    Hmac<Sha256> mac(make_input(32));
    for (auto _ : state) {
        mac.update(message);
        auto tag = mac.finish();
        benchmark::DoNotOptimize(tag);
    }
}
BENCHMARK(BM_hmac_sha256_reused_key);

void BM_hkdf_sha256(benchmark::State& state) {
    const std::vector<std::byte> salt = make_input(32);
    const std::vector<std::byte> secret = make_input(32);
    const std::vector<std::byte> info = make_input(16);
    std::array<std::byte, 32> key{};
    for (auto _ : state) {
        Status status = hkdf<Sha256>(salt, secret, info, key);
        benchmark::DoNotOptimize(status);
        benchmark::DoNotOptimize(key);
    }
}
BENCHMARK(BM_hkdf_sha256);

void BM_constant_time_equal(benchmark::State& state) {
    const std::vector<std::byte> a = make_input(32);
    std::vector<std::byte> b = a;
    for (auto _ : state) {
        benchmark::DoNotOptimize(b);
        bool equal = constant_time_equal(a, b);
        benchmark::DoNotOptimize(equal);
    }
}
BENCHMARK(BM_constant_time_equal);

BENCHMARK(BM_hash<Blake2s>)->Name("blake2s")->Arg(64)->Arg(1024)->Arg(64 * 1024);
BENCHMARK(BM_hash<Blake2b>)->Name("blake2b")->Arg(64)->Arg(1024)->Arg(64 * 1024);

constexpr std::array<std::byte, 32> kKey{std::byte{1}, std::byte{2}, std::byte{3}};
constexpr std::array<std::byte, 12> kNonce{std::byte{7}};

void BM_chacha20(benchmark::State& state) {
    std::vector<std::byte> data = make_input(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        ChaCha20 cipher(kKey, kNonce, 1);
        cipher.apply(data);
        benchmark::DoNotOptimize(data);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
    state.SetLabel(detail::chacha20_implementation());
}
BENCHMARK(BM_chacha20)->Name("chacha20")->Arg(64)->Arg(1024)->Arg(64 * 1024);

void BM_chacha20_portable(benchmark::State& state) {
    std::vector<std::byte> data = make_input(static_cast<std::size_t>(state.range(0)));
    std::array<std::uint32_t, 16> words{0x61707865, 0x3320646e, 0x79622d32, 0x6b206574, 1, 2, 3};
    for (auto _ : state) {
        detail::chacha20_xor_blocks_portable(words, data, data);
        benchmark::DoNotOptimize(data);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_chacha20_portable)->Name("chacha20_portable")->Arg(64 * 1024);

void BM_poly1305(benchmark::State& state) {
    const std::vector<std::byte> data = make_input(static_cast<std::size_t>(state.range(0)));
    for (auto _ : state) {
        auto tag = Poly1305::compute(kKey, data);
        benchmark::DoNotOptimize(tag);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_poly1305)->Name("poly1305")->Arg(64)->Arg(1024)->Arg(64 * 1024);

// Seal in place, as a transport does: the plaintext buffer receives ciphertext and tag.
void BM_chacha20_poly1305_seal(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    std::vector<std::byte> buffer = make_input(size + ChaCha20Poly1305::kTagSize);
    const ChaCha20Poly1305 aead(kKey);
    const std::array<std::byte, 12> aad{};
    for (auto _ : state) {
        aead.seal(kNonce, aad, std::span{buffer}.first(size), buffer);
        benchmark::DoNotOptimize(buffer);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_chacha20_poly1305_seal)
    ->Name("chacha20_poly1305_seal")
    ->Arg(64)
    ->Arg(1024)
    ->Arg(64 * 1024);

void BM_chacha20_poly1305_open(benchmark::State& state) {
    const auto size = static_cast<std::size_t>(state.range(0));
    const ChaCha20Poly1305 aead(kKey);
    std::vector<std::byte> sealed(size + ChaCha20Poly1305::kTagSize);
    aead.seal(kNonce, {}, make_input(size), sealed);
    std::vector<std::byte> opened(size);
    for (auto _ : state) {
        bool authentic = aead.open(kNonce, {}, sealed, opened);
        benchmark::DoNotOptimize(authentic);
        benchmark::DoNotOptimize(opened);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * state.range(0));
}
BENCHMARK(BM_chacha20_poly1305_open)
    ->Name("chacha20_poly1305_open")
    ->Arg(64)
    ->Arg(1024)
    ->Arg(64 * 1024);

// Chained, so each multiplication depends on the last.
template <X25519::Key (*Multiply)(std::span<const std::byte, 32>,
                                  std::span<const std::byte, 32>) noexcept>
void BM_x25519(benchmark::State& state) {
    X25519::Key scalar = kKey;
    X25519::Key point{std::byte{9}};
    for (auto _ : state) {
        point = Multiply(scalar, point);
        scalar[0] = point[0];
    }
    benchmark::DoNotOptimize(point);
}
BENCHMARK(BM_x25519<&X25519::multiply>)->Name("x25519");
BENCHMARK(BM_x25519<&detail::x25519_radix51>)->Name("x25519_radix51");
BENCHMARK(BM_x25519<&detail::x25519_radix25>)->Name("x25519_radix25");

template <Poly1305::Tag (*Tag)(std::span<const std::byte, 32>,
                               std::span<const std::byte>) noexcept>
void BM_poly1305_variant(benchmark::State& state) {
    const std::vector<std::byte> data = make_input(64 * 1024);
    for (auto _ : state) {
        auto tag = Tag(kKey, data);
        benchmark::DoNotOptimize(tag);
    }
    state.SetBytesProcessed(static_cast<std::int64_t>(state.iterations()) * 64 * 1024);
}
BENCHMARK(BM_poly1305_variant<&detail::poly1305_radix64>)->Name("poly1305_radix64");
BENCHMARK(BM_poly1305_variant<&detail::poly1305_radix26>)->Name("poly1305_radix26");

} // namespace
} // namespace degitx::crypto
