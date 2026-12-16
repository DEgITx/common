#pragma once

// DEFLATE (RFC 1951) in its three framings — raw, zlib (RFC 1950) and gzip (RFC 1952) — one-shot
// and streaming, over zlib. Optional component: built with DEGITX_WITH_ZLIB (DEGITX_HAS_COMPRESS
// in <degitx/config.hpp>).
//
//   DEGITX_TRY_ASSIGN(std::string body,
//                     compress::decompress(payload, {.max_output = std::size_t{16} << 20U}));
//   DEGITX_TRY_ASSIGN(std::string packed, compress::compress(text));        // gzip, level 6
//
//   DEGITX_TRY_ASSIGN(compress::Inflater inflater, compress::Inflater::create());
//   for each chunk received:  DEGITX_TRY(inflater.write(chunk, body));
//   at the end of the input:  DEGITX_TRY(inflater.finish());
//
// Decompression is bounded: producing more than max_output bytes in total is
// Errc::limit_exceeded, found after at most one extra byte, so a decompression bomb costs no more
// than the limit. zlib's own memory is fixed by the window (32 KiB at 15 bits, plus about 7 KiB).
//
// Errors: corrupt or truncated data is Errc::data_corrupted (ErrorDomain::zlib with zlib's code
// and message where zlib reports one); options out of range are Errc::invalid_argument; zlib
// running out of memory is Errc::resource_exhausted. After an error an Inflater or Deflater
// fails every call with Errc::invalid_state until reset(); `out` may then hold part of the
// output of the failed call.
//
// Bytes are carried in std::string (input also as std::span<const std::byte>).
// Thread-safety: Inflater and Deflater are used by one thread at a time; distinct objects are
// independent. The free functions are thread-safe.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace degitx::compress {

enum class Format : std::uint8_t {
    raw,    // RFC 1951 without framing: ZIP entries, WebSocket permessage-deflate (RFC 7692)
    zlib,   // RFC 1950, a 2-byte header and an Adler-32 trailer: HTTP "deflate"
    gzip,   // RFC 1952, a header and a CRC-32 + size trailer: HTTP "gzip", .gz files
    detect, // decompression only: gzip or zlib by their header, otherwise raw; this is how
            // browsers read HTTP "deflate", which some servers send raw
};

struct DecompressOptions {
    Format format = Format::detect;
    // Total output, over all write() calls, until reset().
    std::size_t max_output = std::size_t{64} << 20U;
    // 8..15: the LZ77 window is 2^bits bytes. For raw data it must be at least what the
    // compressor used; zlib and gzip data state their window, which must not exceed this.
    int window_bits = 15;
};

struct CompressOptions {
    Format format = Format::gzip; // raw, zlib or gzip
    int level = 6;                // 0 (stored, no compression) .. 9 (smallest, slowest)
    int window_bits = 15;         // 9..15; smaller windows use less memory and compress worse
};

// One-shot forms of Inflater and Deflater below. Declared before the classes, which befriend
// them.
[[nodiscard]] DEGITX_API Result<std::string> decompress(std::span<const std::byte> input,
                                                        const DecompressOptions& options = {});
[[nodiscard]] DEGITX_API Result<std::string> decompress(std::string_view input,
                                                        const DecompressOptions& options = {});
[[nodiscard]] DEGITX_API Result<std::string> compress(std::span<const std::byte> input,
                                                      const CompressOptions& options = {});
[[nodiscard]] DEGITX_API Result<std::string> compress(std::string_view input,
                                                      const CompressOptions& options = {});

// Streaming decompression. A gzip input may hold several members one after another (as
// `cat a.gz b.gz` makes); their outputs are concatenated. Any other data after the end of the
// stream is Errc::data_corrupted.
class Inflater {
public:
    [[nodiscard]] DEGITX_API static Result<Inflater> create(const DecompressOptions& options = {});

    DEGITX_API Inflater(Inflater&& other) noexcept;
    DEGITX_API Inflater& operator=(Inflater&& other) noexcept;
    Inflater(const Inflater&) = delete;
    Inflater& operator=(const Inflater&) = delete;
    DEGITX_API ~Inflater();

    // Decompresses all of `input`, appending the output to `out`.
    [[nodiscard]] DEGITX_API Status write(std::span<const std::byte> input, std::string& out);
    [[nodiscard]] DEGITX_API Status write(std::string_view input, std::string& out);

    // At the end of the input: Errc::data_corrupted if the stream is incomplete (truncated
    // data, or no data at all).
    [[nodiscard]] DEGITX_API Status finish();

    // The end of the stream was seen (for gzip: the end of the last member so far).
    [[nodiscard]] DEGITX_API bool done() const noexcept;
    // Bytes produced since creation or reset().
    [[nodiscard]] DEGITX_API std::uint64_t total_out() const noexcept;

    // Starts a new stream with the same options; clears an error.
    DEGITX_API void reset();

private:
    friend DEGITX_API_FRIEND Result<std::string> decompress(std::span<const std::byte> input,
                                                            const DecompressOptions& options);

    struct State;
    DEGITX_API explicit Inflater(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

// Streaming compression.
class Deflater {
public:
    [[nodiscard]] DEGITX_API static Result<Deflater> create(const CompressOptions& options = {});

    DEGITX_API Deflater(Deflater&& other) noexcept;
    DEGITX_API Deflater& operator=(Deflater&& other) noexcept;
    Deflater(const Deflater&) = delete;
    Deflater& operator=(const Deflater&) = delete;
    DEGITX_API ~Deflater();

    // Compresses `input`, appending whatever output is ready to `out` (zlib holds back data
    // until it has enough to compress well).
    [[nodiscard]] DEGITX_API Status write(std::span<const std::byte> input, std::string& out);
    [[nodiscard]] DEGITX_API Status write(std::string_view input, std::string& out);

    // Appends everything written so far, ending on a byte boundary with an empty stored block
    // (00 00 FF FF), so the receiver can decompress it now. Costs a few bytes and some ratio;
    // for message protocols (WebSocket) and interactive streams.
    [[nodiscard]] DEGITX_API Status flush(std::string& out);

    // Appends the rest and the format's trailer. Afterwards only reset() is allowed.
    [[nodiscard]] DEGITX_API Status finish(std::string& out);

    // Bytes taken since creation or reset().
    [[nodiscard]] DEGITX_API std::uint64_t total_in() const noexcept;

    // Starts a new stream with the same options; clears an error.
    DEGITX_API void reset();

private:
    friend DEGITX_API_FRIEND Result<std::string> compress(std::span<const std::byte> input,
                                                          const CompressOptions& options);

    struct State;
    DEGITX_API explicit Deflater(std::unique_ptr<State> state) noexcept;
    std::unique_ptr<State> state_;
};

} // namespace degitx::compress
