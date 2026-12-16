#include <degitx/core/result.hpp>

#include <gtest/gtest.h>

#include <coroutine>
#include <exception>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

using degitx::Errc;
using degitx::Error;
using degitx::Result;
using degitx::Status;

// --- Compile-time properties ----------------------------------------------------------------

constexpr Result<int> kFive = 5;
constexpr Result<int> kMissing = Errc::not_found;
static_assert(kFive.has_value() && *kFive == 5);
static_assert(!kMissing.has_value() && kMissing == Errc::not_found);
static_assert(kFive.value_or(0) == 5 && kMissing.value_or(7) == 7);
static_assert(Result<int>{3}.transform([](int v) { return v * 2; }) == 6);
static_assert(Status{}.has_value() && !Status{Errc::busy}.has_value());

static_assert(std::is_nothrow_move_constructible_v<Result<std::string>>);
static_assert(!std::is_copy_constructible_v<Result<std::unique_ptr<int>>>);
static_assert(std::is_convertible_v<const char*, Result<std::string>>);
static_assert(!std::is_convertible_v<std::size_t, Result<std::vector<int>>>); // explicit ctor
static_assert(sizeof(Status) == sizeof(Error) + alignof(Error)); // 24 bytes on 64-bit targets

// --- Instrumented value types ---------------------------------------------------------------

// Counts live instances, so leaks and double destruction show up as a non-zero balance.
struct Tracked {
    static inline int live = 0;
    int value = 0;

    explicit Tracked(int v) : value(v) { ++live; }
    Tracked(const Tracked& other) : value(other.value) { ++live; }
    Tracked(Tracked&& other) noexcept : value(std::exchange(other.value, -1)) { ++live; }
    Tracked& operator=(const Tracked&) = default;
    Tracked& operator=(Tracked&& other) noexcept {
        value = std::exchange(other.value, -1);
        return *this;
    }
    ~Tracked() { --live; }
};

// Copy construction throws when `fail` is set. NothrowMove selects between the two strong
// guarantee strategies of Result::reinit_value.
template <bool NothrowMove>
struct ThrowingCopy {
    static inline bool fail = false;
    int value = 0;

    explicit ThrowingCopy(int v) : value(v) {}
    ThrowingCopy(const ThrowingCopy& other) : value(other.value) {
        if (fail) {
            throw std::runtime_error("copy failed");
        }
    }
    ThrowingCopy(ThrowingCopy&& other) noexcept(NothrowMove) : value(other.value) {}
    ThrowingCopy& operator=(const ThrowingCopy&) = default;
    ThrowingCopy& operator=(ThrowingCopy&&) noexcept(NothrowMove) = default;
    ~ThrowingCopy() = default;
};

class ResultTest : public ::testing::Test {
protected:
    void SetUp() override { Tracked::live = 0; }
    void TearDown() override { EXPECT_EQ(Tracked::live, 0); }
};

// --- Construction and observers -------------------------------------------------------------

TEST_F(ResultTest, ValueConstruction) {
    const Result<std::string> r = "abc";
    ASSERT_TRUE(r.has_value());
    EXPECT_TRUE(static_cast<bool>(r));
    EXPECT_EQ(r.value(), "abc");
    EXPECT_EQ(*r, "abc");
    EXPECT_EQ(r->size(), 3U);
}

TEST_F(ResultTest, DefaultConstructionValueInitializes) {
    const Result<int> r;
    ASSERT_TRUE(r.has_value());
    EXPECT_EQ(*r, 0);
}

TEST_F(ResultTest, InPlaceConstruction) {
    const Result<std::vector<int>> sized{std::in_place, 3U, 7};
    EXPECT_EQ(*sized, (std::vector<int>{7, 7, 7}));
    const Result<std::vector<int>> listed{std::in_place, {1, 2, 3}};
    EXPECT_EQ(*listed, (std::vector<int>{1, 2, 3}));
}

TEST_F(ResultTest, ErrorConstruction) {
    const Result<int> from_code = Errc::timed_out;
    const Result<int> from_error = Error{Errc::busy, "locked"};
    const Result<int> from_tag{degitx::kUnexpect, Errc::parse_error, "bad"};
    EXPECT_EQ(from_code.error().code(), Errc::timed_out);
    EXPECT_EQ(from_error.error().message(), "locked");
    EXPECT_EQ(from_tag.error().message(), "bad");
    EXPECT_FALSE(static_cast<bool>(from_tag));
}

TEST_F(ResultTest, ValueOr) {
    Result<std::string> value = "v";
    Result<std::string> error = Errc::closed;
    EXPECT_EQ(value.value_or("fallback"), "v");
    EXPECT_EQ(error.value_or("fallback"), "fallback");
    EXPECT_EQ(std::move(value).value_or("fallback"), "v");
}

TEST_F(ResultTest, MoveOnlyValue) {
    Result<std::unique_ptr<int>> r = std::make_unique<int>(4);
    Result<std::unique_ptr<int>> moved = std::move(r);
    ASSERT_TRUE(moved.has_value());
    EXPECT_EQ(**moved, 4);
    std::unique_ptr<int> out = std::move(moved).value();
    EXPECT_EQ(*out, 4);
}

TEST(ResultDeathTest, ValueOnErrorIsCheckedWithTheErrorText) {
    const Result<int> r = Error{Errc::not_found, "no such key"};
    EXPECT_DEATH_IF_SUPPORTED(
        static_cast<void>(r.value()),
        "Result::value\\(\\) called on an error: no such key.*\n.*result_test\\.cpp");
    const Status s = Errc::closed;
    EXPECT_DEATH_IF_SUPPORTED(s.value(), "Result::value\\(\\) called on an error: closed");
}

TEST(ResultDeathTest, ErrorOnValueIsChecked) {
    const Result<int> r = 1;
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(r.error()),
                              "Result::error\\(\\) called on a value");
    const Status s;
    EXPECT_DEATH_IF_SUPPORTED(static_cast<void>(s.error()),
                              "Result::error\\(\\) called on a value");
}

// --- Copy, move and assignment --------------------------------------------------------------

TEST_F(ResultTest, CopyAndMoveConstruction) {
    const Result<Tracked> value{std::in_place, 1};
    const Result<Tracked> error = Errc::busy;
    Result<Tracked> value_copy = value;
    Result<Tracked> error_copy = error;
    EXPECT_EQ(value_copy->value, 1);
    EXPECT_EQ(error_copy, Errc::busy);
    const Result<Tracked> value_moved = std::move(value_copy);
    const Result<Tracked> error_moved = std::move(error_copy);
    EXPECT_EQ(value_moved->value, 1);
    EXPECT_EQ(error_moved, Errc::busy);
    EXPECT_EQ(Tracked::live, 3);
}

TEST_F(ResultTest, AssignmentCoversAllStateTransitions) {
    Result<Tracked> r{std::in_place, 1};
    const Result<Tracked> other_value{std::in_place, 2};
    const Result<Tracked> other_error = Error{Errc::io_error, "x"};

    r = other_value; // value <- value
    EXPECT_EQ(r->value, 2);
    r = other_error; // value <- error
    EXPECT_EQ(r.error().message(), "x");
    r = Errc::closed; // error <- error
    EXPECT_EQ(r, Errc::closed);
    r = other_value; // error <- value
    EXPECT_EQ(r->value, 2);

    r = Result<Tracked>{Errc::busy}; // move: value <- error
    EXPECT_EQ(r, Errc::busy);
    r = Result<Tracked>{std::in_place, 5}; // move: error <- value
    EXPECT_EQ(r->value, 5);
    r = Tracked{6}; // value assignment
    EXPECT_EQ(r->value, 6);
    r = Error{Errc::cancelled};
    r = Tracked{7}; // value assignment into an error
    EXPECT_EQ(r->value, 7);
    EXPECT_EQ(Tracked::live, 2); // r and other_value
}

TEST_F(ResultTest, SelfAssignment) {
    Result<Tracked> value{std::in_place, 3};
    Result<Tracked> error = Error{Errc::busy, "b"};
    auto& value_ref = value;
    auto& error_ref = error;
    value = value_ref;
    error = error_ref;
    EXPECT_EQ(value->value, 3);
    EXPECT_EQ(error.error().message(), "b");
}

TEST_F(ResultTest, ErrorAssignmentMayAliasTheValue) {
    struct Holder {
        Error error;
    };
    Result<Holder> r{std::in_place, Holder{Error{Errc::busy, "inner"}}};
    r = r->error; // the source lives inside the value that is being replaced
    EXPECT_EQ(r.error().message(), "inner");
}

TEST_F(ResultTest, Emplace) {
    Result<Tracked> r = Errc::busy;
    EXPECT_EQ(r.emplace(8).value, 8);
    EXPECT_EQ(r.emplace(9).value, 9);
    EXPECT_EQ(Tracked::live, 1);
}

template <class T>
void check_strong_guarantee() {
    const Result<T> source{std::in_place, 1};
    Result<T> target = Error{Errc::busy, "kept"};
    T::fail = true;
    EXPECT_THROW(target = source, std::runtime_error);
    T::fail = false;
    ASSERT_FALSE(target.has_value());
    EXPECT_EQ(target.error().message(), "kept");
    target = source;
    EXPECT_EQ(target->value, 1);
}

TEST_F(ResultTest, AssignmentIsStronglyExceptionSafe) {
    check_strong_guarantee<ThrowingCopy<true>>();
    check_strong_guarantee<ThrowingCopy<false>>();
}

// --- Monadic operations ---------------------------------------------------------------------

Result<int> parse_digit(char c) {
    if (c < '0' || c > '9') {
        return Error{Errc::parse_error, "not a digit"};
    }
    return c - '0';
}

TEST_F(ResultTest, AndThen) {
    const auto twice = [](int v) -> Result<int> {
        return v * 2;
    };
    EXPECT_EQ(parse_digit('4').and_then(twice), 8);
    EXPECT_EQ(parse_digit('x').and_then(twice), Errc::parse_error);
    const auto to_string = [](int v) -> Result<std::string> {
        return std::to_string(v);
    };
    EXPECT_EQ(parse_digit('3').and_then(to_string), std::string{"3"});
    const auto to_status = [](int v) -> Status {
        return v > 5 ? Status{} : Status{Errc::out_of_range};
    };
    EXPECT_EQ(parse_digit('2').and_then(to_status), Errc::out_of_range);
}

TEST_F(ResultTest, TransformMovesFromRvalues) {
    Result<std::unique_ptr<int>> r = std::make_unique<int>(5);
    const Result<int> doubled =
        std::move(r).transform([](std::unique_ptr<int>&& p) { return *p * 2; });
    EXPECT_EQ(doubled, 10);

    int calls = 0;
    const Status done = parse_digit('1').transform([&](int) { ++calls; });
    EXPECT_TRUE(done.has_value());
    const Status skipped = parse_digit('?').transform([&](int) { ++calls; });
    EXPECT_EQ(skipped, Errc::parse_error);
    EXPECT_EQ(calls, 1);
}

TEST_F(ResultTest, OrElseRecovers) {
    const auto recover = [](const Error& e) -> Result<int> {
        return e == Errc::parse_error ? Result<int>{0} : Result<int>{e};
    };
    EXPECT_EQ(parse_digit('x').or_else(recover), 0);
    EXPECT_EQ(parse_digit('6').or_else(recover), 6);
}

TEST_F(ResultTest, TransformErrorAndContext) {
    const Result<int> r =
        parse_digit('x').transform_error([](Error&& e) { return std::move(e).with_context("a"); });
    EXPECT_EQ(r.error().message(), "a: not a digit");
    EXPECT_EQ(parse_digit('x').with_context("b").error().message(), "b: not a digit");
    EXPECT_EQ(parse_digit('2').with_context("b"), 2);
}

TEST_F(ResultTest, Comparison) {
    const Result<int> one = 1;
    const Result<long> one_long = 1L;
    const Result<int> error = Errc::busy;
    EXPECT_TRUE(one == 1);
    EXPECT_TRUE(1 == one);
    EXPECT_TRUE(one != 2);
    EXPECT_TRUE(one == one_long);
    EXPECT_FALSE(one == error);
    EXPECT_TRUE(error == Result<int>{Errc::busy});
    EXPECT_TRUE(error == Error{Errc::busy});
    EXPECT_FALSE(error == 1);
    EXPECT_FALSE(one == Errc::busy);
}

// --- Status ---------------------------------------------------------------------------------

TEST(Status, StatesAndAssignment) {
    Status s;
    EXPECT_TRUE(s.has_value());
    s.value();
    s = Error{Errc::closed, "gone"};
    EXPECT_EQ(s.error().message(), "gone");
    Status copy = s;
    EXPECT_EQ(copy, Errc::closed);
    s.emplace();
    EXPECT_TRUE(s.has_value());
    s = copy;
    EXPECT_EQ(s, Errc::closed);
    s = Status{};
    EXPECT_TRUE(s.has_value());
    EXPECT_EQ(s, Status{});
}

TEST(Status, MonadicOperations) {
    const Status ok;
    const Status failed = Errc::busy;
    EXPECT_EQ(ok.and_then([]() -> Result<int> { return 3; }), 3);
    EXPECT_EQ(failed.and_then([]() -> Result<int> { return 3; }), Errc::busy);
    EXPECT_EQ(ok.transform([] { return 4; }), 4);
    EXPECT_EQ(failed.or_else([](const Error&) { return Status{}; }), Status{});
    EXPECT_EQ(Status{Errc::busy}.with_context("x").error().message(), "x: busy");
    EXPECT_EQ(failed.transform_error([](const Error& e) { return e.with_context("y"); })
                  .error()
                  .message(),
              "y: busy");
}

// --- Propagation macros ---------------------------------------------------------------------

Result<int> sum_digits(char a, char b) {
    DEGITX_TRY_ASSIGN(const int x, parse_digit(a));
    int y = 0;
    DEGITX_TRY_ASSIGN(y, parse_digit(b));
    return x + y;
}

Status check_digits(char a, char b) {
    // Two expansions on one line must not collide (a defect of the reference DX_TRY).
    // clang-format off
    DEGITX_TRY(parse_digit(a)); DEGITX_TRY(parse_digit(b));
    // clang-format on
    return {};
}

TEST(Try, PropagatesErrorsAndValues) {
    EXPECT_EQ(sum_digits('2', '3'), 5);
    EXPECT_EQ(sum_digits('x', '3').error().message(), "not a digit");
    EXPECT_EQ(sum_digits('2', 'x'), Errc::parse_error);
    EXPECT_TRUE(check_digits('1', '2').has_value());
    EXPECT_EQ(check_digits('1', '!'), Errc::parse_error);
}

Result<std::unique_ptr<int>> make_ptr(bool ok) {
    if (!ok) {
        return Errc::resource_exhausted;
    }
    return std::make_unique<int>(11);
}

Result<int> deref(bool ok) {
    DEGITX_TRY_ASSIGN(auto ptr, make_ptr(ok)); // moves the move-only value out
    return *ptr;
}

TEST(Try, MovesFromTemporaries) {
    EXPECT_EQ(deref(true), 11);
    EXPECT_EQ(deref(false), Errc::resource_exhausted);
}

Status forward_lvalue(const Result<std::string>& r, std::string& out) {
    DEGITX_TRY_ASSIGN(out, r); // copies: r is not ours to move from
    return {};
}

TEST(Try, CopiesFromLvalues) {
    const Result<std::string> value = std::string(100, 'v');
    const Result<std::string> error = Error{Errc::busy, "kept"};
    std::string out;
    EXPECT_TRUE(forward_lvalue(value, out).has_value());
    EXPECT_EQ(out, *value);
    EXPECT_EQ(forward_lvalue(error, out).error().message(), "kept");
    EXPECT_EQ(error.error().message(), "kept");
}

Status with_context_chain(char c) {
    DEGITX_TRY(parse_digit(c).with_context("reading digit"));
    return {};
}

TEST(Try, WithContext) {
    EXPECT_EQ(with_context_chain('z').error().message(), "reading digit: not a digit");
}

// A minimal eager coroutine, enough to exercise the DEGITX_CO_TRY* macros before the async
// component exists.
template <class T>
class Eager {
public:
    struct promise_type {
        std::optional<T> result;

        Eager get_return_object() {
            return Eager{std::coroutine_handle<promise_type>::from_promise(*this)};
        }
        std::suspend_never initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_value(T value) { result.emplace(std::move(value)); }
        void unhandled_exception() noexcept { std::terminate(); }
    };

    explicit Eager(std::coroutine_handle<promise_type> handle) : handle_(handle) {}
    Eager(const Eager&) = delete;
    Eager& operator=(const Eager&) = delete;
    ~Eager() { handle_.destroy(); }

    T get() { return std::move(*handle_.promise().result); }

private:
    std::coroutine_handle<promise_type> handle_;
};

Eager<Result<int>> co_sum_digits(char a, char b) {
    DEGITX_CO_TRY_ASSIGN(const int x, parse_digit(a));
    DEGITX_CO_TRY(parse_digit(b));
    co_return x + (b - '0');
}

TEST(Try, CoroutineVariants) {
    EXPECT_EQ(co_sum_digits('4', '5').get(), 9);
    EXPECT_EQ(co_sum_digits('a', '5').get(), Errc::parse_error);
    EXPECT_EQ(co_sum_digits('4', 'b').get().error().message(), "not a digit");
}

} // namespace
