# degitx::json

JSON (RFC 8259) for configuration (JSONC), API payloads and storage. Headers:

| Header | Contents |
|---|---|
| `reader.hpp` | `parse_sax`, `ParseOptions`, `DuplicateKeys`, the `Handler` concept |
| `value.hpp` | `Value`, `Array`, `Object`, `Member`, `Kind`, `json::array()`, `json::object()` |
| `parse.hpp` | `parse()`: text → `Value` |
| `patch.hpp` | `merge_patch()` (RFC 7396) |
| `writer.hpp` | `Writer` (streaming), `write()`, `append_string()`, `WriteOptions` |
| `pointer.hpp` | `find_pointer()`, `validate_pointer()` (RFC 6901) |
| `json.hpp` | all of the above |

## One parsing core

`parse_sax` is the only parser. The DOM parser is a handler on top of it, and struct binding
will be another. Grammar, limits and error messages are therefore identical everywhere.

- **Not recursive.** An explicit stack of one byte per level holds the open containers. A deep
  document costs memory bounded by `max_depth` (default 512), never stack frames. 1 MB of `[`
  fails cleanly with `limit_exceeded`.
- **Template plus scanner.** `parse_sax` is a template, so handler calls inline. The work that
  does not depend on the handler is in a compiled `detail::Scanner`: whitespace and comments,
  strings, numbers and error formatting.
- **Strings.** A word-at-a-time scan looks for `"`, `\` and control characters. UTF-8 is
  validated only when a non-ASCII byte was seen.
  - A string without escapes is passed as a view into the input (zero copy).
  - With escapes, it is decoded once into a buffer the parser reuses.
  - Lone surrogates in `\u` escapes are errors: they cannot be represented in UTF-8.
- **Numbers.**
  - Integers accumulate while the grammar is scanned: `on_int64`, or `on_uint64` above
    `INT64_MAX`.
  - Fractions, exponents and integers beyond `uint64_t` go to `degitx::parse_double`, which is
    correctly rounded and locale-free.
  - A literal that overflows `double` (`1e400`) is an error. `-0` stays a `-0.0` double.
- **Errors** read `invalid JSON at line L, column C: <what>`, with columns counted in bytes.
  Line and column are computed only when an error happens. Handlers can stop parsing:
  - with a `stop_reason()` member, the result is a `parse_error` carrying that reason, at the
    token that triggered it (this is how duplicate keys are reported);
  - without one, the result is `cancelled`.
- **JSONC** (`ParseOptions::jsonc()`) allows `//` and `/* */` comments and one trailing comma.
  Nothing else is relaxed.

## Document model

`Value` is 24 bytes:
- a `std::pmr::polymorphic_allocator`;
- a kind tag;
- a union of `bool`, `int64_t`, `uint64_t`, `double`, or a pointer to `String` / `Array` /
  `Object`.

The design decisions:

- **One representation per number.** An integer is `int64` when it fits and `uint64` only above
  `INT64_MAX`. Equality compares numbers by value (`1 == 1.0`).
- **Usage close to nlohmann/json.** The API follows its idioms: literals, building on write,
  `value(key, default)`, structured-binding iteration. Exceptions are replaced by total reads,
  `std::optional` and checked `as<T>()` (see below).
- **Objects** keep insertion order and unique keys (the design benchmarked in librats):
  - up to 16 members, lookup is a linear scan with no extra memory;
  - above 16, an open-addressing index of `uint32_t` positions is added (load ≤ ½,
    rapidhash keys);
  - `erase` keeps the order and rebuilds the index.
- **Allocators follow `std::pmr`.** Every node allocates from its allocator, containers pass it
  to their elements, copies without an allocator use the default resource, and moves between
  different resources copy.
  - `parse(text, options, &arena)` builds the whole tree in a `MonotonicArena`. The test
    verifies this with the default resource set to `null_memory_resource`.
- **Duplicate keys** are an error by default. `keep_first` and `keep_last` are opt-in.
  `keep_first` parses and drops the later value, including nested duplicates inside it.
- **Recursion.** Destruction, copy, equality and writing recurse. The parser's depth limit
  bounds that for parsed documents.

## Reading and building documents

The API follows nlohmann/json closely enough that its idioms carry over. Reads never throw and
never change the document.

```cpp
// Reading: chains that never fail. A missing key or index, or another kind, yields null.
const json::Value& doc = *result;
auto title = doc["items"][0]["title"].get<std::string_view>();  // std::optional
auto same = doc.get("items").get(0).get("title").get<std::string_view>(); // non-const docs too
int port = doc.value("port", 8080);                    // absent or not an int -> 8080
std::string_view host = doc.value("host", "localhost");
for (const auto& [key, value] : doc["headers"].items()) { ... }  // empty unless an object
for (const json::Value& item : doc["items"].elements()) { ... }  // empty unless an array
int count = doc["count"].as<int>();                    // when the kind is known: checked

// Building: literals and writes create structure as needed.
json::Value reply = {{"id", 7}, {"tags", {"a", "b"}}};
reply["user"]["name"] = "x";          // null -> object, at each level
reply["user"]["roles"].push_back("a"); // null -> array
reply["grid"][2] = 1;                 // null -> array, grown with nulls: [null,null,1]
reply.erase("tags");
```

- **`get<T>()`** returns `std::optional<T>` for `bool`, any integer type, `float`/`double`,
  `std::string_view` and `std::string`.
  - Integers are range-checked: `get<std::int8_t>()` of 300 is empty, not wrapped.
  - Doubles are never truncated to integers.
- **`as<T>()`** is the same conversion for callers that know the kind. A mismatch is a checked
  failure (`DEGITX_CHECK`), where nlohmann's `get<T>()` throws.
- **`value(key, fallback)`** treats a present value of the wrong kind like an absent one. That
  suits optional settings. Code that must report a wrong type should use struct binding (next)
  or `find` + `get<T>`.
- **`operator[]` reads and writes differently:**
  - on a const value it is a total read, like `get` (serde_json's `Index`);
  - on a mutable value it builds: a null becomes an object or array, and arrays grow;
  - reading through a mutable reference therefore inserts, as in nlohmann. Read through a
    `const json::Value&` or with `get()` to leave the document untouched;
  - only null changes kind implicitly: `[key]` on a string or number is a checked failure, never
    a silent replacement.
- **Literals** use nlohmann's rule: a list of two-element arrays that start with a string is an
  object, anything else an array. Braces always mean a list (`Value{5}` is `[5]`); write
  `Value(5)` for a scalar, and `json::array()` / `json::object()` when the guess is wrong.
- **Indexes** take any integer type, so `doc[i]` with an `int` needs no cast. A negative index is
  a checked failure on write and null on read.
- **Logging:** `std::format("{}", value)` writes compact JSON.
- **Merge Patch:** `merge_patch(target, patch)` (RFC 7396) applies a partial document. A null
  removes a key, objects merge recursively, everything else replaces. This is the standard way
  to lay user configuration over defaults.

Not taken from nlohmann:
- implicit conversions (`int x = doc["x"]`): they make overloads ambiguous and hide type errors;
- exceptions: replaced by `std::optional`, total reads and checked `as<T>()`;
- silent replacement of non-null values by `operator[]`.

## Writer

- `Writer` appends to a `std::string`. Structure misuse is a debug assertion.
- `write(value)` and `write(out, value)` serialise a tree.
- Output is always valid JSON:
  - strings are escaped;
  - invalid UTF-8 becomes U+FFFD per maximal subpart (`validate_utf8`, on by default);
  - `escape_unicode` writes pure ASCII, using surrogate pairs above U+FFFF;
  - doubles are written shortest round-trip via `std::to_chars`, with `.0` added to integral
    values so they read back as doubles;
  - NaN and ±∞ are written as `null`, as `JSON.stringify` does.
- Pretty output (`indent > 0`) matches `JSON.stringify(v, null, indent)`.
- Writing into a generic sink (a socket buffer) arrives with the async streams.

## Verification

- **Tests:** grammar, numbers, strings, UTF-8 and every error message with its position; limits
  and JSONC; handler stops; the DOM API, the object index across the threshold, equality,
  self-assignment, arena allocation, the three duplicate-key policies; writer output and
  round trips; the RFC 6901 examples.
- **Fuzz target `json`:**
  - SAX and DOM must agree;
  - every parsed document survives write → parse unchanged in compact, pretty and ASCII form;
  - output is valid UTF-8.
- **Benchmarks** (`bench/json`) cover three generated documents:
  - an API feed of 500 items;
  - 10k coordinate pairs;
  - 2000 strings with escapes and Cyrillic.

  Each runs through SAX, DOM (heap and arena), compact and pretty writing, and object lookup.
  With the vcpkg feature `bench-baselines`, nlohmann/json and RapidJSON run on the same
  documents.

## Performance

Windows x64, MSVC release, MiB/s (median of 3), same generated documents for all libraries.

| Benchmark | api (500 items) | numbers (10k pairs) | strings (2000) |
|---|---|---|---|
| `parse_sax` (no DOM) | 1204 | 313 | 1854 |
| `parse` → Value, default heap | 202 | 186 | 840 |
| `parse` → Value, `MonotonicArena` | 349 | 246 | 1322 |
| nlohmann/json 3.12 `parse` | 125 | 87 | 297 |
| RapidJSON `Parse` (full precision) | 657 | 387 | 1060 |
| `write` (compact) | 865 | 372 | 1662 |
| nlohmann/json `dump` | 482 | 278 | 419 |
| RapidJSON `Writer` | 963 | 313 | 1785 |

Object lookup (`find` of the last key): 17 ns at 4 members, 25 ns at 16 (linear scan), 15–17 ns
from 17 to 1024 members (index).

- **Numbers.** Clinger's fast path (mantissa ≤ 2^53, power of ten ≤ 10^22: one exact IEEE
  operation) took the numbers document from 186 to 313 MiB/s in SAX. A randomized test checks it
  against the full conversion. The remaining doubles (17 significant digits) use `from_chars`.
- **DOM.** Arrays are built on a value stack and allocated once at their final size. The DOM is
  1.6–2.8x faster than nlohmann and 1.3–3x slower than RapidJSON on the heap; with an arena,
  strings parse faster than RapidJSON.
  - The remaining cost is allocation: a long string takes two allocations (the `std::pmr::string`
    object and its buffer), and object members grow one by one.
  - The next steps, if a consumer needs them, are single-allocation strings (an API change:
    `as_string()` would return `std::string_view`) and a member stack like the value stack.
  - Eisel–Lemire would bring 17-digit doubles to the fast path.

## Not yet

- Struct binding: `DEGITX_JSON_FIELDS(Type, field...)` with error paths
  (`items[3].title: expected string`), `std::optional` fields, enum name tables and an
  unknown-field policy. This is the next part of stage 2.
