#include <degitx/async/event_loop.hpp>
#include <degitx/async/offload.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/core/ascii.hpp>
#include <degitx/core/assert.hpp>
#include <degitx/http/client.hpp>
#include <degitx/http/detail/syntax.hpp>
#include <degitx/net/any_stream.hpp>
#include <degitx/net/receive_buffer.hpp>
#include <degitx/net/tcp.hpp>

#if DEGITX_HAS_TLS
#include <degitx/tls/stream.hpp>
#endif
#if DEGITX_HAS_COMPRESS
#include <degitx/compress/compress.hpp>
#endif

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstdint>
#include <format>
#include <limits>
#include <span>
#include <system_error>
#include <unordered_map>
#include <utility>
#include <vector>

namespace degitx::http {
namespace {

using namespace std::chrono_literals;

// What one read asks the receive buffer for.
constexpr std::size_t kReadChunk = std::size_t{16} * 1024;
// read_body() reserves at most this much for the Content-Length a server announces.
constexpr std::uint64_t kMaxReserve = std::uint64_t{1} << 20U;
// The body of a redirect is read and dropped up to this size, to keep the connection.
constexpr std::uint64_t kRedirectDiscard = std::uint64_t{64} * 1024;
// How often the idle connections of every origin are checked for expiry.
constexpr async::Clock::Duration kSweepInterval = 1s;
// A connection is not reused within this margin of the server's Keep-Alive timeout, which the
// server may count from a little earlier than the client.
constexpr async::Clock::Duration kKeepAliveMargin = 1s;

net::ConstBuffer bytes(std::string_view text) noexcept {
    return std::as_bytes(std::span(text));
}

// The parts of a URL a request needs.
struct Target {
    bool secure = false;
    std::string host; // for the resolver and the TLS name check: no brackets
    std::uint16_t port = 0;
    std::string origin; // the pool key: "https://example.com:443"
    std::string authority;
    std::string path;
};

Result<Target> target_of(const url::Url& url) {
    Target target;
    if (iequals(url.scheme(), "https")) {
        target.secure = true;
    } else if (!iequals(url.scheme(), "http")) {
        return Error{Errc::invalid_argument, "http: the URL is not an http or https URL"};
    }
#if !DEGITX_HAS_TLS
    if (target.secure) {
        return Error{Errc::unsupported, "http: https needs the tls component"};
    }
#endif
    if (url.host_kind() == url::HostKind::ip_future || url.hostname().empty()) {
        return Error{Errc::invalid_argument, "http: the URL has no usable host"};
    }
    const std::optional<std::uint16_t> port = url.port_or_default();
    DEGITX_ASSERT(port.has_value()); // http and https have default ports
    target.host = ascii_lower(url.hostname());
    target.port = *port;
    target.origin = std::format("{}://{}:{}", target.secure ? "https" : "http", target.host, *port);
    target.authority = ascii_lower(url.host());
    if (url.port() && url.port() != url::default_port(url.scheme())) {
        target.authority += std::format(":{}", *url.port());
    }
    // An empty path stands for "/" (RFC 9112 §3.2.1).
    target.path = url.path().empty() ? "/" : "";
    target.path += url.path_and_query();
    return target;
}

bool idempotent(const ClientRequest& request) {
    constexpr std::array<std::string_view, 6> kMethods{"GET",   "HEAD", "OPTIONS",
                                                       "TRACE", "PUT",  "DELETE"};
    return std::ranges::find(kMethods, request.method) != kMethods.end() ||
           request.headers.contains("Idempotency-Key");
}

// Failures that a server closing an idle connection causes.
bool stale_connection(const Error& error) noexcept {
    const Errc code = error.code();
    return code == Errc::protocol_error || code == Errc::connection_reset ||
           code == Errc::connection_aborted || code == Errc::not_connected;
}

bool is_redirect(int status) noexcept {
    return status == 301 || status == 302 || status == 303 || status == 307 || status == 308;
}

// The timeout=N parameter of a Keep-Alive field (RFC 2068 §19.7.1.1, still sent by servers).
std::optional<std::chrono::seconds> keep_alive_timeout(const Headers& headers) {
    const std::optional<std::string_view> value = headers.get("Keep-Alive");
    if (!value) {
        return std::nullopt;
    }
    std::string_view rest = *value;
    while (!rest.empty()) {
        const std::size_t comma = rest.find(',');
        const std::string_view element = detail::trim_ows(rest.substr(0, comma));
        rest = comma == std::string_view::npos ? std::string_view{} : rest.substr(comma + 1);
        constexpr std::string_view kName = "timeout=";
        if (istarts_with(element, kName)) {
            const std::string_view digits = element.substr(kName.size());
            std::uint32_t seconds = 0;
            const auto [end, error] =
                std::from_chars(digits.data(), digits.data() + digits.size(), seconds);
            if (error == std::errc{} && end == digits.data() + digits.size()) {
                return std::chrono::seconds{seconds};
            }
        }
    }
    return std::nullopt;
}

Status set_length(Headers& headers, std::size_t length) {
    std::array<char, 24> digits{};
    const auto [end, error] = std::to_chars(digits.data(), digits.data() + digits.size(), length);
    DEGITX_ASSERT(error == std::errc{});
    return headers.set("Content-Length", std::string_view(digits.data(), static_cast<std::size_t>(
                                                                             end - digits.data())));
}

// The request head for `target`; `asked_coding` tells whether the client asked for compression.
Status build_head(const ClientRequest& request, const Target& target, const ClientOptions& options,
                  std::string& out, bool& asked_coding) {
    Request head{.method = request.method, .target = target.path};
    DEGITX_TRY(head.headers.add("Host", target.authority));
    for (const Field field : request.headers) {
        if (!iequals(field.name, "Host") && !iequals(field.name, "Content-Length")) {
            DEGITX_TRY(head.headers.add(field.name, field.value));
        }
    }
    if (!options.user_agent.empty() && !request.headers.contains("User-Agent")) {
        DEGITX_TRY(head.headers.add("User-Agent", options.user_agent));
    }
    asked_coding = false;
#if DEGITX_HAS_COMPRESS
    if (options.decompress && !request.headers.contains("Accept-Encoding")) {
        DEGITX_TRY(head.headers.add("Accept-Encoding", "gzip, deflate"));
        asked_coding = true;
    }
#endif
    if (!request.body.empty() || request.method == "POST" || request.method == "PUT" ||
        request.method == "PATCH") {
        DEGITX_TRY(set_length(head.headers, request.body.size()));
    }
    out.clear();
    return append_head(head, out);
}

#if DEGITX_HAS_COMPRESS
// The decompression a body coded with its Content-Encoding needs; nullopt for no coding, several
// codings, or one the client does not know (the body is then passed on as it came).
std::optional<compress::Format> coding_format(const Headers& headers) {
    const std::optional<std::string_view> value = headers.get("Content-Encoding");
    if (!value || headers.count("Content-Encoding") != 1) {
        return std::nullopt;
    }
    const std::string_view coding = detail::trim_ows(*value);
    if (iequals(coding, "gzip") || iequals(coding, "x-gzip")) {
        return compress::Format::gzip;
    }
    if (iequals(coding, "deflate")) {
        return compress::Format::detect; // zlib as specified, or raw as some servers send it
    }
    return std::nullopt;
}
#endif

} // namespace

namespace detail {

// A pooled connection and the parser that reads its responses.
struct ClientConnection {
    ClientConnection(net::AnyStream connected, const ParserLimits& limits)
        : stream(std::move(connected)), parser(limits) {}

    net::AnyStream stream;
    net::ReceiveBuffer in;
    ResponseParser parser;
    async::Clock::TimePoint expires;
};

// The connections of one origin.
struct Origin {
    explicit Origin(std::size_t max_connections) : slots(max_connections) {}

    // One permit per connection in use; a request takes one before it takes a connection, so
    // the connections in use and idle stay within the limit.
    async::Semaphore slots;
    std::vector<std::unique_ptr<ClientConnection>> idle; // the most recently used last
    std::size_t active = 0;
    std::size_t waiting = 0;
};

class Lease;

class ClientState : public std::enable_shared_from_this<ClientState> {
public:
    ClientState(async::ThreadPool& pool, ClientOptions options)
        : pool_(&pool), options_(std::move(options)) {}

    [[nodiscard]] const ClientOptions& options() const noexcept { return options_; }
    [[nodiscard]] std::size_t connections() const noexcept { return connections_; }
    [[nodiscard]] std::size_t idle_connections() const noexcept { return idle_; }

    async::Task<Result<ResponseStream>> open(ClientRequest request);
    async::Task<Result<ClientResponse>> fetch(ClientRequest request);

    void close_idle() noexcept;

    // --- For Lease ----------------------------------------------------------------------------

    void end_lease(const std::string& origin, std::unique_ptr<ClientConnection> connection,
                   bool reusable, async::Clock::Duration keep_for) noexcept;
    void connection_left() noexcept { --connections_; }

private:
    // The final response to `request` sent to `target`, with its head read; one retry on a new
    // connection as the file comment of client.hpp describes.
    async::Task<Result<std::unique_ptr<ClientExchange>>> perform(const ClientRequest* request,
                                                                 const Target* target);
    // A connection to `target`'s origin: an idle one unless `fresh`, else a new one.
    async::Task<Result<Lease>> acquire(const Target* target, bool fresh);
    async::Task<Result<net::AnyStream>> connect(const Target* target);
#if DEGITX_HAS_TLS
    async::Task<Result<tls::Context>> tls_context();
#endif
    Origin& origin(const std::string& key);
    void forget_if_unused(const std::string& key) noexcept;
    void sweep(async::Clock::TimePoint now) noexcept;

    async::ThreadPool* pool_;
    ClientOptions options_;
    std::unordered_map<std::string, std::unique_ptr<Origin>> origins_;
    std::size_t connections_ = 0;
    std::size_t idle_ = 0;
    async::Clock::TimePoint next_sweep_;
#if DEGITX_HAS_TLS
    std::optional<tls::Context> system_tls_;
    async::Mutex tls_mutex_;
#endif
};

// A connection in use with its origin's permit; ending it returns both.
class Lease {
public:
    Lease() noexcept = default;
    Lease(std::weak_ptr<ClientState> state, std::string origin)
        : state_(std::move(state)), origin_(std::move(origin)), holding_(true) {}

    Lease(Lease&& other) noexcept
        : state_(std::move(other.state_)),
          origin_(std::move(other.origin_)),
          connection_(std::move(other.connection_)),
          reused_(other.reused_),
          holding_(std::exchange(other.holding_, false)) {}
    Lease& operator=(Lease&& other) noexcept {
        if (this != &other) {
            end(false, {});
            state_ = std::move(other.state_);
            origin_ = std::move(other.origin_);
            connection_ = std::move(other.connection_);
            reused_ = other.reused_;
            holding_ = std::exchange(other.holding_, false);
        }
        return *this;
    }
    Lease(const Lease&) = delete;
    Lease& operator=(const Lease&) = delete;
    ~Lease() { end(false, {}); }

    void attach(std::unique_ptr<ClientConnection> connection, bool reused) noexcept {
        connection_ = std::move(connection);
        reused_ = reused;
    }
    [[nodiscard]] ClientConnection* connection() const noexcept { return connection_.get(); }
    [[nodiscard]] bool reused() const noexcept { return reused_; }

    // Returns the connection to the pool (reusable) or closes it, and gives the permit back.
    void end(bool reusable, async::Clock::Duration keep_for) noexcept {
        if (!std::exchange(holding_, false)) {
            return;
        }
        if (const std::shared_ptr<ClientState> state = state_.lock()) {
            state->end_lease(origin_, std::move(connection_), reusable, keep_for);
        }
        connection_.reset(); // without the client, the connection just closes
    }

    // Takes the connection out of the pool's care (an upgrade).
    [[nodiscard]] std::unique_ptr<ClientConnection> take() noexcept {
        if (const std::shared_ptr<ClientState> state = state_.lock(); state && connection_) {
            state->connection_left();
        }
        std::unique_ptr<ClientConnection> connection = std::move(connection_);
        end(false, {});
        return connection;
    }

private:
    std::weak_ptr<ClientState> state_;
    std::string origin_;
    std::unique_ptr<ClientConnection> connection_;
    bool reused_ = false;
    bool holding_ = false;
};

// One request's response on a leased connection: the state behind ResponseStream.
class ClientExchange {
public:
    ClientExchange(Lease lease, const ClientOptions& options)
        : lease_(std::move(lease)),
          io_timeout_(options.io_timeout),
          idle_timeout_(options.idle_timeout),
          max_body_(options.limits.max_body_size) {}

    // Sends the request head and body.
    async::Task<Status> send(std::string_view head, std::string_view body);
    // Reads up to the final response head; `received` tells whether any byte arrived.
    async::Task<Status> read_head(std::string_view method, bool asked_coding, bool* received);

    async::Task<Result<std::string_view>> read_some();
    async::Task<Result<std::string>> read_body(std::size_t max_size);
    // Reads and drops the body up to `limit`, to keep the connection; else closes it.
    async::Task<void> discard(std::uint64_t limit);
    Result<Upgraded> upgrade();

    [[nodiscard]] bool reused() const noexcept { return lease_.reused(); }

    Response response;
    url::Url url;
    std::size_t redirects = 0;
    bool decompressed = false;
    bool done = false;
    Headers trailers;

private:
    async::Task<Result<std::size_t>> receive();
    // The body ended: checks the decompressed stream and returns the connection.
    Status complete(bool reusable);
    void fail() noexcept;
    [[nodiscard]] ClientConnection& connection() const noexcept {
        DEGITX_ASSERT(lease_.connection() != nullptr);
        return *lease_.connection();
    }

    Lease lease_;
    async::Clock::Duration io_timeout_;
    async::Clock::Duration idle_timeout_;
    // The inflater's output limit: read only in a build with the compress component.
    [[maybe_unused]] std::uint64_t max_body_;
    async::Clock::Duration keep_for_{};
    std::size_t pending_consume_ = 0; // the body piece handed out, consumed on the next read
    std::uint64_t wire_bytes_ = 0;
    bool failed_ = false;
    bool upgradable_ = false;
#if DEGITX_HAS_COMPRESS
    std::optional<compress::Inflater> inflater_;
    std::string decoded_;
#endif
};

// --- ClientExchange ------------------------------------------------------------------------------

async::Task<Result<std::size_t>> ClientExchange::receive() {
    ClientConnection& conn = connection();
    const std::span<std::byte> space = conn.in.prepare(kReadChunk);
    DEGITX_CO_TRY_ASSIGN(const std::size_t received,
                         co_await async::with_timeout(conn.stream.read_some(space), io_timeout_));
    conn.in.commit(received);
    co_return received;
}

async::Task<Status> ClientExchange::send(std::string_view head, std::string_view body) {
    const std::array<net::ConstBuffer, 2> buffers{bytes(head), bytes(body)};
    const std::span<const net::ConstBuffer> data = std::span(buffers).first(body.empty() ? 1 : 2);
    Status sent = co_await async::with_timeout(connection().stream.write_all(data), io_timeout_);
    if (!sent) {
        fail();
    }
    co_return sent;
}

async::Task<Status> ClientExchange::read_head(std::string_view method, bool asked_coding,
                                              bool* received) {
    ClientConnection& conn = connection();
    conn.parser.set_request_method(method);
    bool final_head = false;
    while (!final_head) {
        while (!conn.in.empty() || !conn.parser.idle()) {
            const Result<ParseResult> step = conn.parser.parse(conn.in.text());
            if (!step) {
                fail();
                co_return step.error();
            }
            conn.in.consume(step->consumed);
            if (step->status == ParseStatus::head) {
                const int status = conn.parser.response().status;
                if (status >= 200 || status == 101) {
                    final_head = true;
                    break;
                }
                continue; // 1xx: its `complete` comes next, then the next response
            }
            if (step->status == ParseStatus::need_more) {
                break;
            }
        }
        if (final_head) {
            break;
        }
        const Result<std::size_t> got = co_await receive();
        if (!got) {
            fail();
            co_return got.error();
        }
        if (*got == 0) {
            fail();
            co_return Error{Errc::protocol_error,
                            "http: the server closed the connection before responding"};
        }
        *received = true;
    }

    response = conn.parser.take_response();
    keep_for_ = idle_timeout_;
    if (const std::optional<std::chrono::seconds> timeout = keep_alive_timeout(response.headers)) {
        keep_for_ = std::min<async::Clock::Duration>(keep_for_, *timeout - kKeepAliveMargin);
    }
    if (conn.parser.content_length() == 0) {
        // No body (HEAD, 204, 304, 101, Content-Length: 0): take the `complete` now.
        const Result<ParseResult> step = conn.parser.parse(conn.in.text());
        DEGITX_ASSERT(step && step->status == ParseStatus::complete && step->consumed == 0);
        if (conn.parser.upgraded()) {
            upgradable_ = true;
            done = true;
            co_return Status{};
        }
        co_return complete(true);
    }
#if DEGITX_HAS_COMPRESS
    if (asked_coding) {
        if (const std::optional<compress::Format> format = coding_format(response.headers)) {
            DEGITX_CO_TRY_ASSIGN(
                compress::Inflater inflater,
                compress::Inflater::create(
                    {.format = *format,
                     .max_output = static_cast<std::size_t>(std::min<std::uint64_t>(
                         max_body_, std::numeric_limits<std::size_t>::max()))}));
            inflater_ = std::move(inflater);
            response.headers.remove("Content-Encoding");
            response.headers.remove("Content-Length");
            decompressed = true;
        }
    }
#else
    static_cast<void>(asked_coding);
#endif
    co_return Status{};
}

async::Task<Result<std::string_view>> ClientExchange::read_some() {
    if (done) {
        co_return std::string_view{};
    }
    if (failed_) {
        co_return Error{Errc::invalid_state, "http: the response body cannot be read"};
    }
    ClientConnection& conn = connection();
    conn.in.consume(std::exchange(pending_consume_, 0));
    while (true) {
        const Result<ParseResult> step = conn.parser.parse(conn.in.text());
        if (!step) {
            fail();
            co_return step.error();
        }
        switch (step->status) {
        case ParseStatus::body:
            wire_bytes_ += step->body.size();
#if DEGITX_HAS_COMPRESS
            if (inflater_) {
                decoded_.clear();
                const Status inflated = inflater_->write(step->body, decoded_);
                conn.in.consume(step->consumed);
                if (!inflated) {
                    fail();
                    co_return inflated.error();
                }
                if (decoded_.empty()) {
                    continue;
                }
                co_return std::string_view(decoded_);
            }
#endif
            pending_consume_ = step->consumed;
            co_return step->body;
        case ParseStatus::complete:
            conn.in.consume(step->consumed);
            DEGITX_CO_TRY(complete(true));
            co_return std::string_view{};
        case ParseStatus::need_more:
            conn.in.consume(step->consumed);
            break;
        case ParseStatus::head:
            DEGITX_UNREACHABLE(); // a head follows a complete message only
        }
        const Result<std::size_t> got = co_await receive();
        if (!got) {
            fail();
            co_return got.error();
        }
        if (*got == 0) {
            const Result<bool> ended = conn.parser.finish();
            if (!ended || !*ended) {
                fail();
                co_return ended ? Error{Errc::protocol_error,
                                        "http: the server closed the connection in the body"}
                                : ended.error();
            }
            DEGITX_CO_TRY(complete(false)); // a body that ran until the close
            co_return std::string_view{};
        }
    }
}

async::Task<Result<std::string>> ClientExchange::read_body(std::size_t max_size) {
    std::string body;
    const std::optional<std::uint64_t> length = lease_.connection() != nullptr && !decompressed
                                                    ? lease_.connection()->parser.content_length()
                                                    : std::nullopt;
    if (length && !done && *length > max_size) {
        fail();
        co_return Error{Errc::limit_exceeded, "http: the response body is too large"};
    }
    if (length && !done) {
        body.reserve(static_cast<std::size_t>(std::min(*length, kMaxReserve)));
    }
    while (true) {
        DEGITX_CO_TRY_ASSIGN(const std::string_view piece, co_await read_some());
        if (piece.empty()) {
            co_return body;
        }
        if (piece.size() > max_size - body.size()) {
            fail();
            co_return Error{Errc::limit_exceeded, "http: the response body is too large"};
        }
        body.append(piece);
    }
}

async::Task<void> ClientExchange::discard(std::uint64_t limit) {
    std::uint64_t dropped = 0;
    while (!done && !failed_) {
        const Result<std::string_view> piece = co_await read_some();
        if (!piece) {
            break;
        }
        dropped += piece->size();
        if (dropped > limit) {
            fail();
        }
    }
}

Result<Upgraded> ClientExchange::upgrade() {
    if (!upgradable_ || lease_.connection() == nullptr) {
        return Error{Errc::invalid_state, "http: the response is not an upgrade"};
    }
    const std::unique_ptr<ClientConnection> conn = lease_.take();
    return Upgraded{.stream = std::move(conn->stream), .buffered = std::string(conn->in.text())};
}

Status ClientExchange::complete(bool reusable) {
    const ClientConnection& conn = connection();
    done = true;
    trailers = conn.parser.trailers();
#if DEGITX_HAS_COMPRESS
    // An empty body with a Content-Encoding (some servers send one) is not a compressed stream.
    if (inflater_ && wire_bytes_ > 0) {
        if (Status finished = inflater_->finish(); !finished) {
            fail();
            return finished;
        }
    }
#endif
    // Bytes after the response that nothing asked for make the connection unusable.
    reusable = reusable && conn.parser.keep_alive() && conn.in.empty() &&
               keep_for_ > async::Clock::Duration::zero();
    lease_.end(reusable, keep_for_);
    return {};
}

void ClientExchange::fail() noexcept {
    failed_ = true;
    lease_.end(false, {});
}

// --- ClientState ---------------------------------------------------------------------------------

Origin& ClientState::origin(const std::string& key) {
    auto [it, inserted] = origins_.try_emplace(key);
    if (inserted) {
        it->second = std::make_unique<Origin>(options_.max_connections_per_origin);
    }
    return *it->second;
}

void ClientState::forget_if_unused(const std::string& key) noexcept {
    const auto it = origins_.find(key);
    if (it != origins_.end() && it->second->active == 0 && it->second->waiting == 0 &&
        it->second->idle.empty()) {
        origins_.erase(it);
    }
}

// Pooling a connection may allocate; failure terminates (§6.3).
// NOLINTNEXTLINE(bugprone-exception-escape)
void ClientState::end_lease(const std::string& origin, std::unique_ptr<ClientConnection> connection,
                            bool reusable, async::Clock::Duration keep_for) noexcept {
    const auto it = origins_.find(origin);
    DEGITX_ASSERT(it != origins_.end());
    Origin& entry = *it->second;
    --entry.active;
    if (connection) {
        async::EventLoop* loop = async::EventLoop::current();
        if (reusable && loop != nullptr) {
            connection->expires = loop->clock().now() + keep_for;
            entry.idle.push_back(std::move(connection));
            ++idle_;
        } else {
            connection.reset();
            --connections_;
        }
    }
    entry.slots.release();
    forget_if_unused(origin);
}

void ClientState::sweep(async::Clock::TimePoint now) noexcept {
    if (now < next_sweep_) {
        return;
    }
    next_sweep_ = now + kSweepInterval;
    for (auto it = origins_.begin(); it != origins_.end();) {
        std::vector<std::unique_ptr<ClientConnection>>& idle = it->second->idle;
        const auto expired = std::ranges::remove_if(
            idle, [now](const std::unique_ptr<ClientConnection>& c) { return c->expires <= now; });
        const auto count = static_cast<std::size_t>(std::ranges::distance(expired));
        idle.erase(expired.begin(), expired.end());
        idle_ -= count;
        connections_ -= count;
        const Origin& entry = *it->second;
        if (entry.active == 0 && entry.waiting == 0 && entry.idle.empty()) {
            it = origins_.erase(it);
        } else {
            ++it;
        }
    }
}

void ClientState::close_idle() noexcept {
    for (auto it = origins_.begin(); it != origins_.end();) {
        Origin& entry = *it->second;
        idle_ -= entry.idle.size();
        connections_ -= entry.idle.size();
        entry.idle.clear();
        if (entry.active == 0 && entry.waiting == 0) {
            it = origins_.erase(it);
        } else {
            ++it;
        }
    }
}

#if DEGITX_HAS_TLS
async::Task<Result<tls::Context>> ClientState::tls_context() {
    if (options_.tls) {
        co_return *options_.tls;
    }
    // Loading the system's roots blocks: once, on the pool, for every request waiting for it.
    DEGITX_CO_TRY_ASSIGN(const async::Mutex::Guard guard, co_await tls_mutex_.lock());
    if (!system_tls_) {
        DEGITX_CO_TRY_ASSIGN(tls::Context context, co_await async::offload(*pool_, [] {
                                 return tls::Context::client();
                             }));
        system_tls_ = std::move(context);
    }
    co_return *system_tls_;
}
#endif

async::Task<Result<net::AnyStream>> ClientState::connect(const Target* target) {
    DEGITX_CO_TRY_ASSIGN(
        net::TcpSocket socket,
        co_await net::connect(*pool_, target->host, target->port, options_.connect));
#if DEGITX_HAS_TLS
    if (target->secure) {
        DEGITX_CO_TRY_ASSIGN(tls::Context context, co_await tls_context());
        DEGITX_CO_TRY_ASSIGN(tls::Stream<net::TcpSocket> stream,
                             co_await tls::Stream<net::TcpSocket>::connect(
                                 std::move(context), std::move(socket), target->host));
        co_return net::AnyStream(std::move(stream));
    }
#endif
    co_return net::AnyStream(std::move(socket));
}

async::Task<Result<Lease>> ClientState::acquire(const Target* target, bool fresh) {
    const async::EventLoop& loop = co_await async::current_loop();
    sweep(loop.clock().now());
    Origin& entry = origin(target->origin);
    ++entry.waiting;
    const Status permitted = co_await entry.slots.acquire();
    --entry.waiting;
    if (!permitted) {
        forget_if_unused(target->origin);
        co_return permitted.error();
    }
    ++entry.active;
    Lease lease(weak_from_this(), target->origin);
    const async::Clock::TimePoint now = loop.clock().now();
    while (!entry.idle.empty()) {
        std::unique_ptr<ClientConnection> conn = std::move(entry.idle.back());
        entry.idle.pop_back();
        --idle_;
        if (!fresh && conn->expires > now) {
            lease.attach(std::move(conn), true);
            co_return lease;
        }
        --connections_; // expired, or suspect after a stale one: closed
    }
    Result<net::AnyStream> stream =
        co_await async::with_timeout(connect(target), options_.connect_timeout);
    if (!stream) {
        co_return std::move(stream).error();
    }
    ++connections_;
    lease.attach(std::make_unique<ClientConnection>(*std::move(stream), options_.limits), false);
    co_return lease;
}

async::Task<Result<std::unique_ptr<ClientExchange>>>
ClientState::perform(const ClientRequest* request, const Target* target) {
    std::string head;
    bool asked_coding = false;
    DEGITX_CO_TRY(build_head(*request, *target, options_, head, asked_coding));
    bool fresh = false;
    while (true) {
        DEGITX_CO_TRY_ASSIGN(Lease lease, co_await acquire(target, fresh));
        auto exchange = std::make_unique<ClientExchange>(std::move(lease), options_);
        bool received = false;
        Status status = co_await exchange->send(head, request->body);
        if (status) {
            status = co_await exchange->read_head(request->method, asked_coding, &received);
        }
        if (status) {
            co_return exchange;
        }
        if (!fresh && exchange->reused() && !received && idempotent(*request) &&
            stale_connection(status.error())) {
            fresh = true; // the server closed the idle connection: once more on a new one
            continue;
        }
        co_return std::move(status).error();
    }
}

async::Task<Result<ResponseStream>> ClientState::open(ClientRequest request) {
    if (request.headers.contains("Transfer-Encoding")) {
        co_return Error{Errc::invalid_argument,
                        "http: the client frames request bodies (no Transfer-Encoding)"};
    }
    std::size_t redirects = 0;
    while (true) {
        Result<Target> target = target_of(request.url);
        if (!target) {
            co_return std::move(target).error().with_context("{}", request.url.text());
        }
        Result<std::unique_ptr<ClientExchange>> exchange = co_await perform(&request, &*target);
        if (!exchange) {
            co_return std::move(exchange).error().with_context("{} {}", request.method,
                                                               request.url.text());
        }
        std::unique_ptr<ClientExchange>& current = *exchange;
        current->redirects = redirects;
        const std::optional<std::string_view> location = current->response.headers.get("Location");
        if (!request.follow_redirects || !is_redirect(current->response.status) || !location ||
            redirects == options_.max_redirects) {
            current->url = std::move(request.url);
            co_return ResponseStream(std::move(current));
        }
        Result<url::Url> next = request.url.resolve(*location);
        if (!next) {
            co_return std::move(next).error().with_context("http: the redirect from {}",
                                                           request.url.text());
        }
        if (!iequals(next->scheme(), "http") && !iequals(next->scheme(), "https")) {
            co_return Error{Errc::unsupported,
                            std::format("http: a redirect to {} is not followed", next->text())};
        }
        co_await current->discard(kRedirectDiscard);
        const int status = current->response.status;
        if ((status == 303 && request.method != "HEAD") ||
            ((status == 301 || status == 302) && request.method == "POST")) {
            request.method = "GET";
            request.body.clear();
            for (const std::string_view name :
                 {"Content-Type", "Content-Encoding", "Content-Language", "Content-Location"}) {
                request.headers.remove(name);
            }
        }
        const Result<Target> next_target = target_of(*next);
        if (!next_target || next_target->origin != target->origin) {
            for (const std::string_view name : {"Authorization", "Cookie", "Proxy-Authorization"}) {
                request.headers.remove(name);
            }
        }
        request.url = *std::move(next);
        ++redirects;
    }
}

async::Task<Result<ClientResponse>> ClientState::fetch(ClientRequest request) {
    DEGITX_CO_TRY_ASSIGN(ResponseStream stream, co_await open(std::move(request)));
    const auto limit = static_cast<std::size_t>(std::min<std::uint64_t>(
        options_.limits.max_body_size, std::numeric_limits<std::size_t>::max()));
    ClientResponse result;
    DEGITX_CO_TRY_ASSIGN(result.body, co_await stream.read_body(limit));
    result.response = std::move(stream.response());
    result.trailers = stream.trailers();
    result.url = stream.url();
    result.redirects = stream.redirects();
    result.decompressed = stream.decompressed();
    co_return result;
}

namespace {

// The entry points: the task holds the state from its creation, so a client destroyed before or
// while the task runs leaves it a working pool.
async::Task<Result<ResponseStream>> open_with(std::shared_ptr<ClientState> state,
                                              ClientRequest request) {
    co_return co_await state->open(std::move(request));
}

async::Task<Result<ClientResponse>> fetch_with(std::shared_ptr<ClientState> state,
                                               Result<ClientRequest> request) {
    if (!request) {
        co_return std::move(request).error();
    }
    co_return co_await state->fetch(*std::move(request));
}

} // namespace

} // namespace detail

// --- ResponseStream ------------------------------------------------------------------------------

ResponseStream::ResponseStream(std::unique_ptr<detail::ClientExchange> exchange) noexcept
    : exchange_(std::move(exchange)) {}
ResponseStream::ResponseStream(ResponseStream&& other) noexcept = default;
ResponseStream& ResponseStream::operator=(ResponseStream&& other) noexcept = default;
ResponseStream::~ResponseStream() = default;

const Response& ResponseStream::response() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->response;
}
Response& ResponseStream::response() noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->response;
}
const url::Url& ResponseStream::url() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->url;
}
std::size_t ResponseStream::redirects() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->redirects;
}
bool ResponseStream::decompressed() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->decompressed;
}
async::Task<Result<std::string_view>> ResponseStream::read_some() {
    DEGITX_CHECK(exchange_ != nullptr);
    return exchange_->read_some();
}
async::Task<Result<std::string>> ResponseStream::read_body(std::size_t max_size) {
    DEGITX_CHECK(exchange_ != nullptr);
    return exchange_->read_body(max_size);
}
bool ResponseStream::body_complete() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->done;
}
const Headers& ResponseStream::trailers() const noexcept {
    DEGITX_ASSERT(exchange_ != nullptr);
    return exchange_->trailers;
}
Result<Upgraded> ResponseStream::upgrade() {
    DEGITX_CHECK(exchange_ != nullptr);
    return exchange_->upgrade();
}

// --- Client --------------------------------------------------------------------------------------

Client::Client(async::ThreadPool& pool, ClientOptions options)
    : state_(std::make_shared<detail::ClientState>(pool, std::move(options))) {
    DEGITX_CHECK(state_->options().max_connections_per_origin > 0);
}

Client::~Client() = default;

async::Task<Result<ResponseStream>> Client::open(ClientRequest request) {
    return detail::open_with(state_, std::move(request));
}

async::Task<Result<ClientResponse>> Client::fetch(ClientRequest request) {
    return detail::fetch_with(state_, std::move(request));
}

async::Task<Result<ClientResponse>> Client::get(std::string_view url) {
    Result<url::Url> parsed = url::Url::parse(url);
    if (!parsed) {
        return detail::fetch_with(state_, std::move(parsed).error().with_context("http: {}", url));
    }
    return detail::fetch_with(state_, ClientRequest{.url = *std::move(parsed)});
}

void Client::close_idle() noexcept {
    state_->close_idle();
}
std::size_t Client::connections() const noexcept {
    return state_->connections();
}
std::size_t Client::idle_connections() const noexcept {
    return state_->idle_connections();
}
const ClientOptions& Client::options() const noexcept {
    return state_->options();
}

// --- Validators ----------------------------------------------------------------------------------

Validators Validators::from(const Headers& response_headers) {
    Validators validators;
    validators.etag = std::string(response_headers.get("ETag").value_or(std::string_view{}));
    validators.last_modified =
        std::string(response_headers.get("Last-Modified").value_or(std::string_view{}));
    return validators;
}

Status Validators::apply(Headers& request_headers) const {
    if (!etag.empty()) {
        DEGITX_TRY(request_headers.set("If-None-Match", etag));
    }
    if (!last_modified.empty()) {
        DEGITX_TRY(request_headers.set("If-Modified-Since", last_modified));
    }
    return {};
}

} // namespace degitx::http
