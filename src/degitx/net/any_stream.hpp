#pragma once

// AnyStream: any net::Stream behind one type, so protocol code that keeps connections (an HTTP
// server, a connection pool) handles TCP and TLS alike without being a template.
//
//   net::AnyStream stream(std::move(tcp));                      // or a tls::Stream<TcpSocket>
//   DEGITX_CO_TRY(co_await stream.write_all(request));
//   DEGITX_CO_TRY_ASSIGN(std::size_t n, co_await stream.read_some(buffer));
//
// The wrapped stream lives on the heap (one allocation per connection); every operation is one
// virtual call that returns the wrapped stream's own task, so the I/O itself costs nothing more.
// Operations follow the wrapped stream's rules (loop, cancellation, one reader and one writer at
// a time, the stream and buffers outliving the operation).
//
// Writing several buffers uses the stream's vectored write_all when it has one (TcpSocket);
// otherwise small buffers are joined into one write (a TLS record instead of several) and large
// ones are written in turn. shutdown() ends the outgoing stream: shutdown() of the stream
// (tls::Stream sends close_notify) or shutdown_write() (TcpSocket); Errc::unsupported for a
// stream with neither. close() destroys the wrapped stream, which closes it.
//
// Using an AnyStream that holds no stream (default-constructed, moved from, closed) is a checked
// failure.

#include <degitx/async/task.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/core/result.hpp>
#include <degitx/net/io.hpp>
#include <degitx/net/stream.hpp>

#include <concepts>
#include <cstddef>
#include <cstring>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace degitx::net {

class AnyStream {
public:
    // Buffers of at most this many bytes in all are joined into one write when the stream has no
    // vectored write.
    static constexpr std::size_t kJoinLimit = std::size_t{16} * 1024;

    // Holds no stream.
    AnyStream() noexcept = default;

    template <class S>
        requires(Stream<S> && !std::same_as<S, AnyStream> && std::is_move_constructible_v<S>)
    explicit AnyStream(S stream) : impl_(std::make_unique<Model<S>>(std::move(stream))) {}

    [[nodiscard]] bool is_open() const noexcept { return impl_ != nullptr; }

    // Reads at least one byte, waiting for it; 0 is the end of the stream.
    [[nodiscard]] async::Task<Result<std::size_t>> read_some(MutableBuffer buffer) {
        return impl().read_some(buffer);
    }
    [[nodiscard]] async::Task<Status> write_all(ConstBuffer data) { return impl().write_all(data); }
    [[nodiscard]] async::Task<Status> write_all(std::string_view text) {
        return impl().write_all(std::as_bytes(std::span(text)));
    }
    // Writes the buffers in order (see the file comment).
    [[nodiscard]] async::Task<Status> write_all(std::span<const ConstBuffer> buffers) {
        return impl().write_vectored(buffers);
    }
    // Ends the outgoing stream; reading goes on (see the file comment).
    [[nodiscard]] async::Task<Status> shutdown() { return impl().shutdown(); }

    // Destroys the wrapped stream, closing it. No operation may be running.
    void close() noexcept { impl_.reset(); }

private:
    template <class S>
    static constexpr bool kHasVectoredWrite = requires(S& s, std::span<const ConstBuffer> b) {
        { s.write_all(b) } -> std::same_as<async::Task<Status>>;
    };
    template <class S>
    static constexpr bool kHasShutdown = requires(S& s) {
        { s.shutdown() } -> std::same_as<async::Task<Status>>;
    };
    template <class S>
    static constexpr bool kHasShutdownWrite = requires(S& s) {
        { s.shutdown_write() } -> std::same_as<Status>;
    };

    class Concept {
    public:
        Concept() = default;
        Concept(const Concept&) = delete;
        Concept& operator=(const Concept&) = delete;
        Concept(Concept&&) = delete;
        Concept& operator=(Concept&&) = delete;
        virtual ~Concept() = default;

        virtual async::Task<Result<std::size_t>> read_some(MutableBuffer buffer) = 0;
        virtual async::Task<Status> write_all(ConstBuffer data) = 0;
        virtual async::Task<Status> write_vectored(std::span<const ConstBuffer> buffers) = 0;
        virtual async::Task<Status> shutdown() = 0;
    };

    template <class S>
    class Model final : public Concept {
    public:
        explicit Model(S stream) noexcept(std::is_nothrow_move_constructible_v<S>)
            : stream_(std::move(stream)) {}

        async::Task<Result<std::size_t>> read_some(MutableBuffer buffer) override {
            return stream_.read_some(buffer);
        }
        async::Task<Status> write_all(ConstBuffer data) override { return stream_.write_all(data); }
        async::Task<Status> write_vectored(std::span<const ConstBuffer> buffers) override {
            if constexpr (kHasVectoredWrite<S>) {
                return stream_.write_all(buffers);
            } else {
                return write_in_turn(&stream_, buffers);
            }
        }
        async::Task<Status> shutdown() override {
            if constexpr (kHasShutdown<S>) {
                return stream_.shutdown();
            } else if constexpr (kHasShutdownWrite<S>) {
                return ready(stream_.shutdown_write());
            } else {
                return ready(Error{Errc::unsupported, "the stream cannot end its output alone"});
            }
        }

    private:
        S stream_;
    };

    template <class S>
    static async::Task<Status> write_in_turn(S* stream, std::span<const ConstBuffer> buffers) {
        std::size_t total = 0;
        for (const ConstBuffer buffer : buffers) {
            total += buffer.size();
        }
        if (buffers.size() > 1 && total <= kJoinLimit) {
            std::vector<std::byte> joined(total);
            std::size_t at = 0;
            for (const ConstBuffer buffer : buffers) {
                if (!buffer.empty()) {
                    std::memcpy(joined.data() + at, buffer.data(), buffer.size());
                    at += buffer.size();
                }
            }
            co_return co_await stream->write_all(ConstBuffer(joined));
        }
        for (const ConstBuffer buffer : buffers) {
            if (!buffer.empty()) {
                DEGITX_CO_TRY(co_await stream->write_all(buffer));
            }
        }
        co_return Status{};
    }

    static async::Task<Status> ready(Status status) { co_return status; }

    [[nodiscard]] Concept& impl() const {
        DEGITX_CHECK(impl_ != nullptr);
        return *impl_;
    }

    std::unique_ptr<Concept> impl_;
};

} // namespace degitx::net
