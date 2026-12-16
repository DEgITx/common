#pragma once

// Parsing a JSON document into a json::Value.
//
//   DEGITX_TRY_ASSIGN(json::Value config, json::parse(text, json::ParseOptions::jsonc()));
//
//   MonotonicArena arena;                              // the whole tree in one arena
//   Result<json::Value> doc = json::parse(text, {}, &arena);
//
// Grammar, limits and error messages are those of parse_sax (reader.hpp); repeated object keys
// follow ParseOptions::duplicate_keys (an error by default). The result owns copies of all
// strings, so `text` may be released afterwards. Thread-safety: uses only its arguments.

#include <degitx/core/export.hpp>
#include <degitx/core/result.hpp>
#include <degitx/json/reader.hpp>
#include <degitx/json/value.hpp>

#include <string_view>

namespace degitx::json {

// Nodes are allocated with `alloc`; pass a memory_resource pointer such as &arena.
[[nodiscard]] DEGITX_API Result<Value> parse(std::string_view text,
                                             const ParseOptions& options = {},
                                             const Value::allocator_type& alloc = {});

} // namespace degitx::json
