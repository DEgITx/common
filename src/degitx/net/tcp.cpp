#include <degitx/core/assert.hpp>
#include <degitx/net/platform/socket_api.hpp>
#include <degitx/net/stream.hpp>
#include <degitx/net/tcp.hpp>

#include <algorithm>
#include <array>
#include <format>
#include <utility>

namespace degitx::net {

static_assert(Stream<TcpSocket>);

namespace detail {

Result<OwnedSocket> OwnedSocket::create(async::EventLoop& loop, async::SocketHandle socket) {
    Result<async::Readiness> readiness = async::Readiness::create(loop, socket);
    if (!readiness) {
        close_socket(socket);
        return std::move(readiness).error();
    }
    OwnedSocket owned;
    owned.readiness_ = std::move(*readiness);
    owned.socket_ = socket;
    owned.loop_ = &loop;
    return owned;
}

void OwnedSocket::close() noexcept {
    if (socket_ != async::kInvalidSocket) {
        // Unregister before closing: the OS may reuse the number at once.
        readiness_.reset();
        close_socket(std::exchange(socket_, async::kInvalidSocket));
        loop_ = nullptr;
    }
}

} // namespace detail

namespace {

// Opens a socket of `kind` for `family` and prepares waits on `loop`.
[[nodiscard]] Result<detail::OwnedSocket> open_owned(async::EventLoop& loop, IpFamily family,
                                                     detail::SocketKind kind) {
    DEGITX_TRY_ASSIGN(const async::SocketHandle socket, detail::open_socket(family, kind));
    return detail::OwnedSocket::create(loop, socket);
}

} // namespace

// --- TcpSocket -------------------------------------------------------------------------------

Result<TcpSocket> TcpSocket::adopt(async::EventLoop& loop, async::SocketHandle socket) {
    DEGITX_TRY_ASSIGN(detail::OwnedSocket owned, detail::OwnedSocket::create(loop, socket));
    return TcpSocket(std::move(owned));
}

async::Task<Result<TcpSocket>> TcpSocket::connect(Endpoint endpoint) {
    async::EventLoop& loop = co_await async::current_loop();
    const auto failed = [&endpoint](Error error) {
        return std::move(error).with_context(std::format("connecting to {}", endpoint));
    };
    Result<detail::OwnedSocket> socket =
        open_owned(loop, endpoint.address.family(), detail::SocketKind::tcp);
    if (!socket) {
        co_return failed(std::move(socket).error());
    }
    const Result<bool> connected = detail::connect_socket(socket->get(), endpoint);
    if (!connected) {
        co_return failed(connected.error());
    }
    if (!*connected) {
        // Writable (or failed) when the handshake ends; SO_ERROR tells which.
        if (Result<async::IoEvents> waited = co_await socket->readiness().writable(); !waited) {
            co_return failed(std::move(waited).error());
        }
        if (Status status = detail::connect_error(socket->get()); !status) {
            co_return failed(std::move(status).error());
        }
    }
    co_return TcpSocket(std::move(*socket));
}

Result<IoResult> TcpSocket::try_read_some(MutableBuffer buffer) {
    DEGITX_CHECK_MSG(is_open(), "read from a closed TcpSocket");
    if (buffer.empty()) {
        return IoResult::done(0);
    }
    return detail::receive(socket_.get(), buffer);
}

async::Task<Result<std::size_t>> TcpSocket::read_some(MutableBuffer buffer) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const IoResult result, try_read_some(buffer));
        if (!result.would_block) {
            co_return result.bytes;
        }
        DEGITX_CO_TRY(co_await socket_.readiness().readable());
    }
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Result<std::size_t>> TcpSocket::read_some(ReceiveBuffer& buffer,
                                                      std::size_t min_space) {
    const MutableBuffer space = buffer.prepare(std::max<std::size_t>(min_space, 1));
    DEGITX_CO_TRY_ASSIGN(const std::size_t bytes, co_await read_some(space));
    buffer.commit(bytes);
    co_return bytes;
}

async::Task<Status> TcpSocket::read_exact(MutableBuffer buffer) {
    while (!buffer.empty()) {
        DEGITX_CO_TRY_ASSIGN(const std::size_t bytes, co_await read_some(buffer));
        if (bytes == 0) {
            co_return Error(Errc::closed, "the stream ended before the expected bytes");
        }
        buffer = buffer.subspan(bytes);
    }
    co_return Status();
}

Result<IoResult> TcpSocket::try_write_some(ConstBuffer data) {
    DEGITX_CHECK_MSG(is_open(), "write to a closed TcpSocket");
    if (data.empty()) {
        return IoResult::done(0);
    }
    return detail::send(socket_.get(), data);
}

Result<IoResult> TcpSocket::try_write_vectored(std::span<const ConstBuffer> buffers) {
    DEGITX_CHECK_MSG(is_open(), "write to a closed TcpSocket");
    if (buffers.empty()) {
        return IoResult::done(0);
    }
    if (buffers.size() == 1) {
        return try_write_some(buffers.front());
    }
    return detail::send_vectored(socket_.get(), buffers);
}

async::Task<Result<std::size_t>> TcpSocket::write_some(ConstBuffer data) {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const IoResult result, try_write_some(data));
        if (!result.would_block) {
            co_return result.bytes;
        }
        DEGITX_CO_TRY(co_await socket_.readiness().writable());
    }
}

async::Task<Status> TcpSocket::write_all(ConstBuffer data) {
    while (!data.empty()) {
        DEGITX_CO_TRY_ASSIGN(const IoResult result, try_write_some(data));
        if (result.would_block) {
            DEGITX_CO_TRY(co_await socket_.readiness().writable());
            continue;
        }
        data = data.subspan(result.bytes);
    }
    co_return Status();
}

async::Task<Status> TcpSocket::write_all(std::string_view text) {
    co_return co_await write_all(std::as_bytes(std::span(text)));
}

async::Task<Status> TcpSocket::write_all(std::span<const ConstBuffer> buffers) {
    std::array<ConstBuffer, kMaxIoBuffers> batch{};
    std::size_t index = 0;  // the first buffer not fully written
    std::size_t offset = 0; // bytes of it already written
    while (true) {
        // Skip empty buffers so that a batch never starts with one.
        while (index < buffers.size() && offset == buffers[index].size()) {
            ++index;
            offset = 0;
        }
        if (index == buffers.size()) {
            co_return Status();
        }
        std::size_t count = 0;
        for (std::size_t i = index; i < buffers.size() && count < batch.size(); ++i) {
            batch[count++] = i == index ? buffers[i].subspan(offset) : buffers[i];
        }
        DEGITX_CO_TRY_ASSIGN(const IoResult result,
                             try_write_vectored(std::span(batch.data(), count)));
        if (result.would_block) {
            DEGITX_CO_TRY(co_await socket_.readiness().writable());
            continue;
        }
        std::size_t written = result.bytes;
        while (written > 0) {
            const std::size_t left = buffers[index].size() - offset;
            if (written < left) {
                offset += written;
                break;
            }
            written -= left;
            ++index;
            offset = 0;
        }
    }
}

// NOLINTNEXTLINE(cppcoreguidelines-avoid-reference-coroutine-parameters): outlives the task
async::Task<Status> TcpSocket::write_all(SendBuffer& buffer) {
    std::array<ConstBuffer, kMaxIoBuffers> batch{};
    while (!buffer.empty()) {
        const std::size_t count = buffer.gather(batch);
        DEGITX_CO_TRY_ASSIGN(const IoResult result,
                             try_write_vectored(std::span(batch.data(), count)));
        if (result.would_block) {
            DEGITX_CO_TRY(co_await socket_.readiness().writable());
            continue;
        }
        buffer.pop_front(result.bytes);
    }
    co_return Status();
}

Status TcpSocket::shutdown_write() {
    DEGITX_CHECK_MSG(is_open(), "shutdown of a closed TcpSocket");
    return detail::shutdown_send(socket_.get());
}

void TcpSocket::close_with_reset() noexcept {
    if (is_open()) {
        // Best effort: if the option cannot be set, the close is graceful.
        static_cast<void>(detail::set_option(socket_.get(), detail::SocketOption::linger_reset, 1));
        socket_.close();
    }
}

Result<Endpoint> TcpSocket::local_endpoint() const {
    DEGITX_CHECK_MSG(is_open(), "local_endpoint of a closed TcpSocket");
    return detail::local_endpoint(socket_.get());
}

Result<Endpoint> TcpSocket::peer_endpoint() const {
    DEGITX_CHECK_MSG(is_open(), "peer_endpoint of a closed TcpSocket");
    return detail::peer_endpoint(socket_.get());
}

Status TcpSocket::set_no_delay(bool enabled) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed TcpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::no_delay, enabled ? 1 : 0);
}

Status TcpSocket::set_keep_alive(bool enabled) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed TcpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::keep_alive, enabled ? 1 : 0);
}

Status TcpSocket::set_receive_buffer_size(int bytes) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed TcpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::receive_buffer, bytes);
}

Status TcpSocket::set_send_buffer_size(int bytes) {
    DEGITX_CHECK_MSG(is_open(), "option of a closed TcpSocket");
    return detail::set_option(socket_.get(), detail::SocketOption::send_buffer, bytes);
}

// --- TcpListener -----------------------------------------------------------------------------

Result<TcpListener> TcpListener::listen(async::EventLoop& loop, const Endpoint& endpoint,
                                        const ListenOptions& options) {
    const auto failed = [&endpoint](Error error) {
        return std::move(error).with_context(std::format("listening on {}", endpoint));
    };
    Result<detail::OwnedSocket> socket =
        open_owned(loop, endpoint.address.family(), detail::SocketKind::tcp);
    if (!socket) {
        return failed(std::move(socket).error());
    }
    const async::SocketHandle handle = socket->get();
    Status status = detail::set_option(handle, detail::SocketOption::reuse_address, 1);
    if (status) {
        status = detail::set_option(handle, detail::SocketOption::exclusive_address, 1);
    }
    if (status && endpoint.address.is_v6()) {
        status =
            detail::set_option(handle, detail::SocketOption::v6_only, options.dual_stack ? 0 : 1);
    }
    if (status) {
        status = detail::bind_socket(handle, endpoint);
    }
    if (status) {
        status = detail::listen_socket(handle, std::max(options.backlog, 1));
    }
    if (!status) {
        return failed(std::move(status).error());
    }
    return TcpListener(std::move(*socket));
}

Result<std::optional<TcpSocket>> TcpListener::try_accept() {
    DEGITX_CHECK_MSG(is_open(), "accept on a closed TcpListener");
    DEGITX_TRY_ASSIGN(const async::SocketHandle accepted, detail::accept_socket(socket_.get()));
    if (accepted == async::kInvalidSocket) {
        return std::optional<TcpSocket>();
    }
    DEGITX_TRY_ASSIGN(detail::OwnedSocket owned,
                      detail::OwnedSocket::create(*socket_.loop(), accepted));
    return std::optional<TcpSocket>(TcpSocket(std::move(owned)));
}

async::Task<Result<TcpSocket>> TcpListener::accept() {
    while (true) {
        DEGITX_CO_TRY_ASSIGN(std::optional<TcpSocket> socket, try_accept());
        if (socket) {
            co_return std::move(*socket);
        }
        DEGITX_CO_TRY(co_await socket_.readiness().readable());
    }
}

Result<Endpoint> TcpListener::local_endpoint() const {
    DEGITX_CHECK_MSG(is_open(), "local_endpoint of a closed TcpListener");
    return detail::local_endpoint(socket_.get());
}

} // namespace degitx::net
