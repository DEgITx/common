#pragma once

// JSON Pointer (RFC 6901): addressing a value inside a document by a path string, e.g. for
// field mappings kept in configuration.
//
//   const json::Value* title = json::find_pointer(doc, "/items/0/title");
//
// "" is the whole document; each "/token" selects an object member (with "~1" for '/' and
// "~0" for '~') or an array element (decimal index without leading zeros). Lookup returns
// nullptr when the path does not exist or the pointer is malformed; validate_pointer()
// distinguishes the two, e.g. when loading configuration.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/json/value.hpp>

#include <string_view>

namespace degitx::json {

[[nodiscard]] DEGITX_API const Value* find_pointer(const Value& root, std::string_view pointer);
[[nodiscard]] DEGITX_API Value* find_pointer(Value& root, std::string_view pointer);

// Errc::invalid_argument for a malformed pointer (not starting with '/', a bad '~' escape).
[[nodiscard]] DEGITX_API Status validate_pointer(std::string_view pointer);

} // namespace degitx::json
