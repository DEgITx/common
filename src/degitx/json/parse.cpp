#include <degitx/core/utf8.hpp>
#include <degitx/json/parse.hpp>

#include <format>
#include <string>
#include <utility>
#include <vector>

namespace degitx::json {
namespace {

// Builds a Value from parse events.
//
// Array elements collect on a shared value stack and move into an exactly sized Array when the
// array closes: one allocation per array instead of one per growth step, and no spare
// capacity. Objects under construction sit on their own stack (duplicate keys must be detected
// as they arrive); each object frame remembers the member value its next value goes to. Those
// slots stay valid: an object's members only change between its own values.
class DomBuilder {
public:
    DomBuilder(DuplicateKeys duplicates, const Value::allocator_type& alloc)
        : alloc_(alloc), root_(alloc), duplicates_(duplicates) {}

    bool on_null() { return scalar(nullptr); }
    bool on_bool(bool value) { return scalar(value); }
    bool on_int64(std::int64_t value) { return scalar(value); }
    bool on_uint64(std::uint64_t value) { return scalar(value); }
    bool on_double(double value) { return scalar(value); }
    bool on_string(std::string_view value) { return scalar(value); }

    bool on_key(std::string_view key) {
        if (skipping_) {
            return true;
        }
        auto [value, inserted] = objects_.back().insert(key, Value(nullptr, alloc_));
        if (!inserted) {
            switch (duplicates_) {
            case DuplicateKeys::error:
                reason_ = std::format("duplicate key \"{}\"", utf8_truncate(key, 64));
                return false;
            case DuplicateKeys::keep_first:
                skipping_ = true; // parse the value, keep nothing
                return true;
            case DuplicateKeys::keep_last:
                value = Value(nullptr, alloc_);
                break;
            }
        }
        frames_.back().slot = &value;
        return true;
    }

    bool on_begin_object() {
        if (skipping_) {
            ++skip_depth_;
            return true;
        }
        objects_.emplace_back(alloc_);
        frames_.push_back(Frame{.array = false, .start = 0, .slot = nullptr});
        return true;
    }

    bool on_begin_array() {
        if (skipping_) {
            ++skip_depth_;
            return true;
        }
        frames_.push_back(Frame{.array = true, .start = values_.size(), .slot = nullptr});
        return true;
    }

    bool on_end_object() {
        if (skipping_) {
            return end_skipped();
        }
        Object object = std::move(objects_.back());
        objects_.pop_back();
        frames_.pop_back();
        place(Value(std::move(object), alloc_));
        return true;
    }

    bool on_end_array() {
        if (skipping_) {
            return end_skipped();
        }
        const std::size_t start = frames_.back().start;
        frames_.pop_back();
        Array array(alloc_);
        array.reserve(values_.size() - start);
        for (std::size_t i = start; i < values_.size(); ++i) {
            array.push_back(std::move(values_[i]));
        }
        values_.erase(values_.begin() + static_cast<std::ptrdiff_t>(start), values_.end());
        place(Value(std::move(array), alloc_));
        return true;
    }

    [[nodiscard]] std::string_view stop_reason() const noexcept { return reason_; }

    [[nodiscard]] Value take() { return std::move(root_); }

private:
    struct Frame {
        bool array;
        std::size_t start; // arrays: index of the first element in values_
        Value* slot;       // objects: the value of the last key
    };

    template <class T>
    bool scalar(T&& value) {
        if (skipping_) {
            skipping_ = skip_depth_ != 0;
            return true;
        }
        place(Value(std::forward<T>(value), alloc_));
        return true;
    }

    bool end_skipped() {
        --skip_depth_;
        skipping_ = skip_depth_ != 0;
        return true;
    }

    void place(Value value) {
        if (frames_.empty()) {
            root_ = std::move(value);
        } else if (frames_.back().array) {
            values_.push_back(std::move(value));
        } else {
            *frames_.back().slot = std::move(value);
        }
    }

    Value::allocator_type alloc_;
    Value root_;
    std::vector<Frame> frames_;
    std::vector<Value> values_;   // elements of the open arrays
    std::vector<Object> objects_; // the open objects
    DuplicateKeys duplicates_;
    bool skipping_ = false; // inside the value of a dropped duplicate key
    std::size_t skip_depth_ = 0;
    std::string reason_;
};

static_assert(Handler<DomBuilder>);

} // namespace

Result<Value> parse(std::string_view text, const ParseOptions& options,
                    const Value::allocator_type& alloc) {
    DomBuilder builder(options.duplicate_keys, alloc);
    DEGITX_TRY(parse_sax(text, builder, options));
    return builder.take();
}

} // namespace degitx::json
