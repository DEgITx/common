# degitx::bencode

Bencode (BEP 3) is the encoding of BitTorrent metainfo files and of the DHT's KRPC messages. It has
four kinds of values: integers, byte strings, lists and dictionaries with byte-string keys.
`degitx::bencode` decodes them without copying and writes them canonically. It was written for
librats (its DHT and BitTorrent stack) and replaced the decoder librats had.

```cpp
namespace bencode = degitx::bencode;

bencode::Document doc;                                   // reused for every datagram
DEGITX_TRY(bencode::decode(datagram, doc));
bencode::Node root = doc.root();
std::optional<std::string_view> y = root.find("y").get_string();
std::optional<std::string_view> id = root.find("a").find("id").get_string();  // no checks needed
std::span<const std::byte> info = root.find("info").raw();   // verbatim bytes: the info-hash

std::vector<std::uint8_t> packet;
bencode::Writer w(packet);
w.begin_dict();
w.key("r"); w.begin_dict(); w.key("id"); w.value(node_id); w.end_dict();
w.key("t"); w.value(transaction);
w.key("y"); w.value("r");
w.end_dict();
```

Headers: `document.hpp` (`decode`, `Document`, `Node`, `DecodeOptions`), `writer.hpp` (`Writer`),
`bencode.hpp` (both).

## Decoding

- **An index, not a tree.** `decode()` makes one pass over the input and writes one 8-byte token
  per value: its offset and, for a list or dictionary, the distance to the token after it. Each
  container is followed by an end token, and the root by one more. The bytes of any value are
  then `[its offset, the next token's offset)`. That gives `raw()` for free, and a string's
  bytes are its token's offset plus the size of the `12:` header. Nothing else is allocated: no
  node per value, no string copies.
- **Zero-copy.** Strings are views into the input. The input must outlive the `Document` and
  everything taken from it.
- **Reuse.** `decode(data, doc)` reuses the document's token storage. A DHT node that decodes
  every datagram into one `Document` allocates only until it has seen its largest message.
  `decode(data)` returns a new `Document`, with an optional `std::pmr` allocator for its index.
- **Nodes are handles.** A `Node` is two pointers (token, input). It stays valid while its
  `Document` lives and is not decoded into again, also after the `Document` is moved into another
  with the same allocator.
- **Not recursive.** The open containers are a stack whose size `max_depth` bounds (default 100,
  libtorrent's). Deeper input fails with `limit_exceeded`, never with a stack overflow.

What it accepts, and why:

- **Integers** in the int64 range, written canonically: no leading zeros, no `-0`, at least one
  digit. Rejecting non-canonical integers keeps one encoding per value.
- **Strings** of any bytes. A length with leading zeros (`03:abc`) is accepted: some encoders write
  it, the meaning is unambiguous, and BitTorrent hashes the verbatim bytes anyway.
- **Dictionary keys in any order, but never repeated.** Canonical bencode sorts keys, not every
  encoder does, and nothing is ambiguous about an unsorted dictionary. A repeated key is
  ambiguous (which value wins?), so it is an error. A dictionary whose keys arrive in order costs
  one comparison per key, usually decided by the first byte. A dictionary with a key out of order
  is sorted once at its end, O(n log n), so a hostile dictionary of descending keys cannot cost
  O(n²).
- **One value spanning the whole input**, unless `allow_trailing_data` is set. A BitTorrent
  `ut_metadata` message is a dictionary followed by raw bytes; with the option the root is decoded
  and its `raw().size()` is where the raw bytes start.

Limits (`DecodeOptions`):

- `max_depth`, default 100;
- `max_values`, default 2,000,000: integers, strings with keys, lists and dictionaries;
- `max_size`, no default limit. An input of 4 GiB or more is refused in any case, because offsets
  are 32-bit.

Errors are `Errc::parse_error` or `Errc::limit_exceeded`, with the byte offset:
`invalid bencode at offset 12: repeated key`. On failure the `Document` is empty.

## Reading

- **Total reads for hostile input.** `find(key)` and `at(index)` return an empty `Node` when there
  is nothing to return: the node is of another kind, the key is absent, the index is past the end,
  or the node itself is empty. `get_integer()` and `get_string()` return `std::nullopt` the same
  way. `elements()` and `items()` of anything but a list or a dictionary are empty ranges. So
  `root.find("r").find("nodes").get_string()` needs no check along the way.
- **Checked reads for validated data.** `as_integer()` and `as_string()` abort on a node of
  another kind (`DEGITX_CHECK`), like `json::Value::as_*`.
- **Linear lookups.** `find()` compares the keys of a dictionary in turn. `at()` and `size()` of a
  list or dictionary count its elements. Bencode dictionaries are small (KRPC messages,
  metainfo fields). A consumer that needs many keys of a large dictionary iterates `items()` once.
- **Integers are read when asked for.** The decoder validated the digits, `get_integer()` converts
  them.

## Writer

- **Streaming.** `Writer` appends to any growable byte buffer: `std::string`,
  `std::vector<std::uint8_t>`, `std::vector<std::byte>`. `bencode::Writer w(packet)` deduces the
  buffer type.
- **Canonical output is the caller's order.** A streaming writer cannot sort, so the keys of each
  dictionary must be written in ascending byte order, each once. Iterating a
  `std::map<std::string, T>` gives that order. In debug builds the writer checks it, and the rest
  of the structure (a key where a value is due, unbalanced ends, two top-level values), with
  assertions. Release builds do not check, so they keep no state for it.
- **`raw()`** copies an encoded value as it is: a `Node::raw()` from a decoded document, or an info
  dictionary kept verbatim.
- **Values.** Integers of any integral type but `bool` and the character types (a `uint64_t` above
  `INT64_MAX` is written correctly, `decode` then refuses it). Strings from `std::string_view`,
  `const char*`, `std::span<const std::byte>` or `std::span<const std::uint8_t>`, so a
  `std::array<std::uint8_t, 20>` node id goes in directly.

There is no mutable tree. To change a decoded document, write a new one: copy what stays with
`raw()`, write what changes.

## MSVC and store forwarding

A token is two `uint32_t`. Assigned as `tokens[i] = Token(offset, info)`, MSVC builds the
temporary on the stack with two 4-byte stores and copies it with one 8-byte load. That load
cannot be forwarded from the two pending stores and stalls for about a dozen cycles: it made
decoding 2.5 times slower. The decoder writes the two fields separately, and keeps the innermost
container's state in separate locals for the same reason. `degitx::json` met the same effect with
16-byte `std::string_view` copies (see its Performance section).

## Verification

- **Tests:** every integer and string form, accepted and rejected, with its error message and
  offset; lists, dictionaries, empty and binary keys; key order: sorted, unsorted, repeated in
  sorted and unsorted dictionaries, byte order of keys above 0x7f; a 1000-key dictionary in
  descending order; structural errors; trailing data; the depth, value and size limits; the BEP 5
  KRPC examples; empty nodes; reusing a `Document`; nodes surviving a move; byte inputs; an arena
  allocator; aborting accessors (death tests). Writer: integers at the int64 and uint64 limits,
  binary strings, a KRPC query into a byte vector, appending to a non-empty buffer, `raw()`
  round trips, `std::map` key order, and every misuse assertion in debug builds.
- **Fuzz target `bencode`:** decoding never crashes. Every node's `raw()` decodes alone to an
  equal value. `find()` and `at()` agree with iteration. The canonical re-encoding (keys sorted)
  decodes to an equal value and encodes to the same bytes again.
- **Benchmarks** (`bench/bencode`) use three generated documents: a KRPC `get_peers` query (97
  bytes), a `get_peers` response with 8 nodes and 8 peers (368 bytes), and the metainfo of a
  torrent with 1000 files and 2000 pieces (97 KB). Each is decoded into a reused or a new
  `Document`, decoded and read field by field, and re-encoded; a KRPC reply is built from its
  fields.

## Performance

Windows x64, MSVC release, P-cores, median of 3.

| Benchmark | query (97 B) | response (368 B) | metainfo (97 KB) |
|---|---|---|---|
| `decode` into a reused `Document` | 33 ns | 56 ns | 18 µs (5.0 GiB/s) |
| `decode` into a new `Document` | 83 ns | 94 ns | 18 µs |
| `decode` and read the fields | 78 ns | 123 ns | 33 µs |
| `Writer`: re-encode the document | 71 ns | 157 ns | 51 µs |

A KRPC reply (`id`, 8 nodes, token) written into a new byte vector takes 81 ns.

Against the decoder this one replaced in librats (`librats::BencodeValue`: an owning tree of
`std::string` and sorted `std::vector`s), on the same documents and the same reads, built into
one binary:
- decoding and reading are 5.5x faster on the query, 7x on the response and 8.5x on the metainfo;
- building and encoding a KRPC reply is 10x faster;
- re-encoding the metainfo is 1.7x faster.

## Not yet

- Integers beyond int64: valid bencode, but nothing librats reads needs them, so `decode` refuses
  them.
- A mutable tree, and a SAX interface: neither has a consumer.
