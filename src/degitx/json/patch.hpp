#pragma once

// JSON Merge Patch (RFC 7396): applying a partial document to another, e.g. user configuration
// over built-in defaults.
//
//   json::Value config = defaults;
//   json::merge_patch(config, user_config);
//
// An object patch merges member by member, recursively: a null member removes the key, any
// other value replaces or merges into it. A non-object patch replaces the target entirely
// (arrays are replaced, never merged). The target keeps its allocator. Recursion follows the
// nesting of `patch`, which must not be (part of) `target`.

#include <degitx/core/export.hpp>
#include <degitx/json/value.hpp>

namespace degitx::json {

DEGITX_API void merge_patch(Value& target, const Value& patch);

} // namespace degitx::json
