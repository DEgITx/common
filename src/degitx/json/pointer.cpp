#include <degitx/core/parse.hpp>
#include <degitx/json/pointer.hpp>

#include <format>
#include <string>

namespace degitx::json {
namespace {

// Decodes one reference token into `out` (reusing its capacity). False on a bad '~' escape.
bool decode_token(std::string_view token, std::string& out) {
    out.clear();
    for (std::size_t i = 0; i < token.size(); ++i) {
        if (token[i] != '~') {
            out.push_back(token[i]);
            continue;
        }
        if (i + 1 == token.size() || (token[i + 1] != '0' && token[i + 1] != '1')) {
            return false;
        }
        out.push_back(token[i + 1] == '0' ? '~' : '/');
        ++i;
    }
    return true;
}

// An array index: "0" or digits without a leading zero.
bool parse_index(std::string_view token, std::size_t& index) {
    if (token.empty() || (token.size() > 1 && token[0] == '0')) {
        return false;
    }
    const Result<std::size_t> value = parse_int<std::size_t>(token);
    if (!value || token[0] == '+') {
        return false;
    }
    index = *value;
    return true;
}

template <class V>
V* find(V& root, std::string_view pointer) {
    if (pointer.empty()) {
        return &root;
    }
    if (pointer.front() != '/') {
        return nullptr;
    }
    V* current = &root;
    std::string token;
    std::size_t start = 1;
    for (;;) {
        const std::size_t slash = pointer.find('/', start);
        const std::string_view raw = pointer.substr(
            start, slash == std::string_view::npos ? std::string_view::npos : slash - start);
        if (!decode_token(raw, token)) {
            return nullptr;
        }
        if (current->is_object()) {
            current = current->find(token);
        } else if (current->is_array()) {
            std::size_t index = 0;
            if (!parse_index(token, index) || index >= current->size()) {
                return nullptr;
            }
            current = &(*current)[index];
        } else {
            return nullptr;
        }
        if (current == nullptr || slash == std::string_view::npos) {
            return current;
        }
        start = slash + 1;
    }
}

} // namespace

const Value* find_pointer(const Value& root, std::string_view pointer) {
    return find(root, pointer);
}

Value* find_pointer(Value& root, std::string_view pointer) {
    return find(root, pointer);
}

Status validate_pointer(std::string_view pointer) {
    if (!pointer.empty() && pointer.front() != '/') {
        return Error{Errc::invalid_argument,
                     std::format("JSON pointer \"{}\" must be empty or start with '/'", pointer)};
    }
    for (std::size_t i = 0; i < pointer.size(); ++i) {
        if (pointer[i] == '~' &&
            (i + 1 == pointer.size() || (pointer[i + 1] != '0' && pointer[i + 1] != '1'))) {
            return Error{Errc::invalid_argument,
                         std::format("JSON pointer \"{}\": '~' at offset {} must be followed by "
                                     "0 or 1",
                                     pointer, i)};
        }
    }
    return {};
}

} // namespace degitx::json
