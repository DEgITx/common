#include <degitx/compress/compress.hpp>
#include <degitx/core/assert.hpp>

// next_in is then `const Bytef*`, so input needs no const_cast.
#define ZLIB_CONST
#include <zlib.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace degitx::compress {
namespace {

// avail_in and avail_out are 32-bit: larger inputs go to zlib in pieces.
constexpr std::size_t kMaxPiece = std::size_t{1} << 30U;
constexpr std::size_t kMaxChunk = std::size_t{256} << 10U;

[[nodiscard]] std::span<const std::byte> as_bytes(std::string_view text) noexcept {
    return std::as_bytes(std::span{text.data(), text.size()});
}

[[nodiscard]] Error zlib_error(int code, const z_stream& stream, std::string_view what) {
    Errc errc = Errc::internal;
    if (code == Z_MEM_ERROR) {
        errc = Errc::resource_exhausted;
    } else if (code == Z_DATA_ERROR || code == Z_NEED_DICT || code == Z_BUF_ERROR) {
        errc = Errc::data_corrupted;
    }
    Error error{errc, ErrorDomain::zlib, code};
    if (stream.msg != nullptr) {
        error = std::move(error).with_context(std::string_view{stream.msg});
    }
    return std::move(error).with_context(what);
}

[[nodiscard]] Error invalid_state() {
    return {Errc::invalid_state, "compression stream failed or finished earlier; reset() it"};
}

[[nodiscard]] int zlib_window_bits(Format format, int bits) noexcept {
    switch (format) {
    case Format::raw:
        return -bits;
    case Format::gzip:
        return bits + 16;
    case Format::zlib:
    case Format::detect:
        break;
    }
    return bits;
}

// RFC 1952 magic, or an RFC 1950 header (deflate method, window up to 32 KiB, check bits);
// anything else is taken as raw deflate.
[[nodiscard]] Format detect_format(std::uint8_t first, std::uint8_t second) noexcept {
    if (first == 0x1F && second == 0x8B) {
        return Format::gzip;
    }
    const unsigned header = (unsigned{first} << 8U) | second;
    if ((first & 0x0FU) == 8 && (first >> 4U) <= 7 && header % 31 == 0) {
        return Format::zlib;
    }
    return Format::raw;
}

// How much to reserve for decompressing all of `input` at once, so the output is not copied
// as it grows. gzip ends with the size of its (last) member's data modulo 2^32: exact for a
// single member under 4 GiB. Otherwise a guess. Either way never above the output limit or what
// deflate can expand the input to (1032:1), so a lying trailer costs no more than that.
[[nodiscard]] std::size_t output_size_hint(std::span<const std::byte> input,
                                           const DecompressOptions& options) noexcept {
    std::size_t hint = input.size() * 3;
    const bool gzip = options.format == Format::gzip ||
                      (options.format == Format::detect && input.size() >= 2 &&
                       input[0] == std::byte{0x1F} && input[1] == std::byte{0x8B});
    if (gzip && input.size() >= 18) {
        const std::span<const std::byte> size = input.last(4);
        hint = std::to_integer<std::size_t>(size[0]) |
               (std::to_integer<std::size_t>(size[1]) << 8U) |
               (std::to_integer<std::size_t>(size[2]) << 16U) |
               (std::to_integer<std::size_t>(size[3]) << 24U);
    }
    const std::size_t expansion_cap =
        input.size() > kMaxPiece ? kMaxPiece : (input.size() * 1032) + 64;
    return std::min({hint, options.max_output, expansion_cap});
}

[[nodiscard]] Bytef* output_at(std::string& out, std::size_t offset) noexcept {
    return reinterpret_cast<Bytef*>(out.data() + offset);
}

} // namespace

// --- Inflater ---------------------------------------------------------------------------------

struct Inflater::State {
    DecompressOptions options;
    z_stream stream{};
    Format format = Format::detect;
    bool initialized = false;
    std::array<std::uint8_t, 2> head{}; // the first bytes, while detecting the format
    std::size_t head_size = 0;
    bool done = false;
    bool failed = false;
    bool whole_capacity = false; // set by decompress()
    std::uint64_t total_out = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;
    ~State() { end(); }

    void end() noexcept {
        if (initialized) {
            inflateEnd(&stream);
            initialized = false;
        }
        stream = z_stream{};
    }

    [[nodiscard]] Status fail(Error error) {
        failed = true;
        return error;
    }

    [[nodiscard]] Status init(Format resolved) {
        format = resolved;
        const int code = inflateInit2_(&stream, zlib_window_bits(resolved, options.window_bits),
                                       ZLIB_VERSION, static_cast<int>(sizeof(z_stream)));
        if (code != Z_OK) {
            return fail(zlib_error(code, stream, "starting decompression"));
        }
        initialized = true;
        return {};
    }

    // Inflates until the input is used up or the stream ends.
    [[nodiscard]] Status run(std::string& out) {
        while (true) {
            const std::size_t left = options.max_output - static_cast<std::size_t>(total_out);
            std::size_t chunk = std::clamp<std::size_t>(std::size_t{stream.avail_in} * 4,
                                                        std::size_t{4} << 10U, kMaxChunk);
            if (whole_capacity) {
                // decompress() reserved the expected size: one call fills it. Streaming calls
                // do not, or each would zero the rest of the capacity again.
                chunk = std::max(chunk, std::min(out.capacity() - out.size(), kMaxPiece));
            }
            if (left < chunk) {
                chunk = left + 1; // one byte past the limit shows that it is exceeded
            }
            const std::size_t old_size = out.size();
            out.resize(old_size + chunk);
            stream.next_out = output_at(out, old_size);
            stream.avail_out = static_cast<uInt>(chunk);
            const int code = inflate(&stream, Z_NO_FLUSH);
            const std::size_t produced = chunk - stream.avail_out;
            out.resize(old_size + produced);
            total_out += produced;
            if (total_out > options.max_output) {
                return fail(
                    Error{Errc::limit_exceeded,
                          std::format("decompressed data exceeds {} bytes", options.max_output)});
            }
            if (code == Z_STREAM_END) {
                done = true;
                return {};
            }
            if (code == Z_BUF_ERROR) {
                return {}; // no progress possible: all input is used
            }
            if (code != Z_OK) {
                return fail(zlib_error(code, stream, "decompressing"));
            }
            if (stream.avail_in == 0 && stream.avail_out != 0) {
                return {};
            }
        }
    }

    [[nodiscard]] Status feed(std::span<const std::byte> input, std::string& out) {
        while (!input.empty()) {
            if (done) {
                // Only gzip continues: with the next member.
                if (format != Format::gzip) {
                    return fail(Error{Errc::data_corrupted, "data after the end of the stream"});
                }
                inflateReset(&stream);
                done = false;
            }
            const std::size_t piece = std::min(input.size(), kMaxPiece);
            stream.next_in = reinterpret_cast<const Bytef*>(input.data());
            stream.avail_in = static_cast<uInt>(piece);
            const Status status = run(out);
            input = input.subspan(piece - stream.avail_in);
            stream.next_in = nullptr;
            stream.avail_in = 0;
            DEGITX_TRY(status);
        }
        return {};
    }
};

Inflater::Inflater(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {}
Inflater::Inflater(Inflater&& other) noexcept = default;
Inflater& Inflater::operator=(Inflater&& other) noexcept = default;
Inflater::~Inflater() = default;

Result<Inflater> Inflater::create(const DecompressOptions& options) {
    if (options.window_bits < 8 || options.window_bits > 15) {
        return Error{Errc::invalid_argument, "decompression window bits must be 8..15"};
    }
    auto state = std::make_unique<State>();
    state->options = options;
    state->format = options.format;
    return Inflater{std::move(state)};
}

Status Inflater::write(std::span<const std::byte> input, std::string& out) {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Inflater");
    State& state = *state_;
    if (state.failed) {
        return invalid_state();
    }
    if (!state.initialized) {
        if (state.options.format != Format::detect) {
            DEGITX_TRY(state.init(state.options.format));
        } else {
            while (state.head_size < state.head.size() && !input.empty()) {
                state.head[state.head_size++] = static_cast<std::uint8_t>(input.front());
                input = input.subspan(1);
            }
            if (state.head_size < state.head.size()) {
                return {};
            }
            DEGITX_TRY(state.init(detect_format(state.head[0], state.head[1])));
            DEGITX_TRY(state.feed(std::as_bytes(std::span{state.head}), out));
        }
    }
    return state.feed(input, out);
}

Status Inflater::write(std::string_view input, std::string& out) {
    return write(as_bytes(input), out);
}

Status Inflater::finish() {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Inflater");
    State& state = *state_;
    if (state.failed) {
        return invalid_state();
    }
    if (state.done) {
        return {};
    }
    if (!state.initialized && state.head_size == 0) {
        return state.fail(Error{Errc::data_corrupted, "no compressed data"});
    }
    return state.fail(Error{Errc::data_corrupted, "compressed data is truncated"});
}

bool Inflater::done() const noexcept {
    return state_ != nullptr && state_->done;
}

std::uint64_t Inflater::total_out() const noexcept {
    return state_ != nullptr ? state_->total_out : 0;
}

void Inflater::reset() {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Inflater");
    State& state = *state_;
    state.end();
    state.format = state.options.format;
    state.head_size = 0;
    state.done = false;
    state.failed = false;
    state.total_out = 0;
}

// --- Deflater ---------------------------------------------------------------------------------

struct Deflater::State {
    CompressOptions options;
    z_stream stream{};
    bool initialized = false;
    bool finished = false;
    bool failed = false;
    std::uint64_t total_in = 0;

    State() = default;
    State(const State&) = delete;
    State& operator=(const State&) = delete;
    State(State&&) = delete;
    State& operator=(State&&) = delete;
    ~State() {
        if (initialized) {
            deflateEnd(&stream);
        }
    }

    [[nodiscard]] Status init() {
        const int code =
            deflateInit2_(&stream, options.level, Z_DEFLATED,
                          zlib_window_bits(options.format, options.window_bits), 8,
                          Z_DEFAULT_STRATEGY, ZLIB_VERSION, static_cast<int>(sizeof(z_stream)));
        if (code != Z_OK) {
            return zlib_error(code, stream, "starting compression");
        }
        initialized = true;
        return {};
    }

    [[nodiscard]] Status fail(Error error) {
        failed = true;
        return error;
    }

    // Deflates `input` with `flush` applied after its last byte.
    [[nodiscard]] Status process(std::span<const std::byte> input, int flush, std::string& out) {
        if (failed || finished) {
            return invalid_state();
        }
        do {
            const std::size_t piece = std::min(input.size(), kMaxPiece);
            const bool last = piece == input.size();
            const int mode = last ? flush : Z_NO_FLUSH;
            stream.next_in = reinterpret_cast<const Bytef*>(input.data());
            stream.avail_in = static_cast<uInt>(piece);
            int code = Z_OK;
            do {
                // Enough for the piece in one go (deflateBound), within reason; anything zlib
                // held back makes the loop run again.
                const std::size_t chunk =
                    std::clamp<std::size_t>(deflateBound(&stream, stream.avail_in), 64, kMaxChunk);
                const std::size_t old_size = out.size();
                out.resize(old_size + chunk);
                stream.next_out = output_at(out, old_size);
                stream.avail_out = static_cast<uInt>(chunk);
                code = deflate(&stream, mode);
                out.resize(old_size + chunk - stream.avail_out);
                if (code == Z_STREAM_ERROR) {
                    return fail(zlib_error(code, stream, "compressing"));
                }
            } while (stream.avail_out == 0 || (mode == Z_FINISH && code != Z_STREAM_END));
            total_in += piece;
            input = input.subspan(piece);
            stream.next_in = nullptr;
            stream.avail_in = 0;
        } while (!input.empty());
        if (flush == Z_FINISH) {
            finished = true;
        }
        return {};
    }
};

Deflater::Deflater(std::unique_ptr<State> state) noexcept : state_(std::move(state)) {}
Deflater::Deflater(Deflater&& other) noexcept = default;
Deflater& Deflater::operator=(Deflater&& other) noexcept = default;
Deflater::~Deflater() = default;

Result<Deflater> Deflater::create(const CompressOptions& options) {
    if (options.format == Format::detect) {
        return Error{Errc::invalid_argument, "Format::detect is for decompression only"};
    }
    if (options.level < 0 || options.level > 9) {
        return Error{Errc::invalid_argument, "compression level must be 0..9"};
    }
    if (options.window_bits < 9 || options.window_bits > 15) {
        return Error{Errc::invalid_argument, "compression window bits must be 9..15"};
    }
    auto state = std::make_unique<State>();
    state->options = options;
    DEGITX_TRY(state->init());
    return Deflater{std::move(state)};
}

Status Deflater::write(std::span<const std::byte> input, std::string& out) {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Deflater");
    if (input.empty()) {
        return state_->failed || state_->finished ? Status{invalid_state()} : Status{};
    }
    return state_->process(input, Z_NO_FLUSH, out);
}

Status Deflater::write(std::string_view input, std::string& out) {
    return write(as_bytes(input), out);
}

Status Deflater::flush(std::string& out) {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Deflater");
    return state_->process({}, Z_SYNC_FLUSH, out);
}

Status Deflater::finish(std::string& out) {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Deflater");
    return state_->process({}, Z_FINISH, out);
}

std::uint64_t Deflater::total_in() const noexcept {
    return state_ != nullptr ? state_->total_in : 0;
}

void Deflater::reset() {
    DEGITX_ASSERT_MSG(state_ != nullptr, "use of a moved-from Deflater");
    State& state = *state_;
    deflateReset(&state.stream);
    state.finished = false;
    state.failed = false;
    state.total_in = 0;
}

// --- One-shot ---------------------------------------------------------------------------------

Result<std::string> decompress(std::span<const std::byte> input, const DecompressOptions& options) {
    DEGITX_TRY_ASSIGN(Inflater inflater, Inflater::create(options));
    std::string out;
    out.reserve(output_size_hint(input, options));
    inflater.state_->whole_capacity = true;
    DEGITX_TRY(inflater.write(input, out));
    DEGITX_TRY(inflater.finish());
    return out;
}

Result<std::string> decompress(std::string_view input, const DecompressOptions& options) {
    return decompress(as_bytes(input), options);
}

Result<std::string> compress(std::span<const std::byte> input, const CompressOptions& options) {
    DEGITX_TRY_ASSIGN(const Deflater deflater, Deflater::create(options));
    std::string out;
    DEGITX_TRY(deflater.state_->process(input, Z_FINISH, out));
    return out;
}

Result<std::string> compress(std::string_view input, const CompressOptions& options) {
    return compress(as_bytes(input), options);
}

} // namespace degitx::compress
