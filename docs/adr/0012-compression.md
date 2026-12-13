# 0012. Compression: zlib behind a small streaming API with a hard output limit

Status: Accepted
Date: 2026-12-13

## Context
Stage 6b adds `degitx::compress`. Its users:
- `http` (stage 6c) decodes `gzip` and `deflate` response bodies and may compress responses;
- `ws` (stage 7) needs raw deflate with sync flushes for permessage-deflate (RFC 7692);
- dxdemon reads compressed feeds and may store compressed content.

The open question from PLAN §4 was which library: zlib or zlib-ng, and whether to keep a
dependency-free inflate (the `puff`-style decoder from ii) as a fallback.

Decompression is the dangerous direction: the input comes from the network, and deflate can
expand 1 KiB into 1 MiB, so an unbounded decoder is a memory exhaustion attack.

## Decision
1. **zlib, as the optional dependency already planned.**
   - It is the vcpkg feature `zlib`, the option `DEGITX_WITH_ZLIB`, `DEGITX_HAS_COMPRESS` in
     `<degitx/config.hpp>` and `ErrorDomain::zlib`. Our presets and CI turn it on, MinGW too
     (it builds there, unlike OpenSSL).
   - zlib is everywhere, small, and has the zlib license.
   - zlib-ng in its compatibility mode is a drop-in replacement with the same API. Switching
     is a vcpkg change, if benchmarks ever show that decompression matters.
   - No own inflate: the ii decoder works bit by bit and byte by byte (PLAN appendix A), and a
     second decoder would double the attack surface for a build without zlib. Builds without
     zlib have no `compress`, and `http` then does not ask for compressed bodies.
2. **One header, zlib kept out of it.**
   - `Format` is `raw`, `zlib`, `gzip`, or `detect`. `detect` is for decompression only: gzip
     or zlib by their header, otherwise raw, which is how browsers read HTTP `deflate`.
   - `Inflater` and `Deflater` are streaming objects that own their zlib state privately.
   - `decompress()` and `compress()` are the one-shot forms.
   - Bytes come in as `span<const std::byte>` or `string_view`, and go out appended to a
     `std::string`.
3. **Decompression has a hard limit on output, `max_output` (64 MiB by default).**
   - zlib gets at most one byte of output space past the limit, so a bomb is stopped after
     the limit plus one byte, whatever the ratio.
   - zlib's own memory is fixed by the window.
4. **Strict framing.**
   - Concatenated gzip members are read one after another, as `gzip -d` does.
   - Any other data after the end of a stream is `Errc::data_corrupted`, and so is a
     truncated stream or an empty input.
   - Errors poison the object until `reset()`, as in `tls::Stream`.
5. **Flushing is explicit.** `Deflater::flush()` is a sync flush, ending with
   `00 00 FF FF`, which is what RFC 7692 builds on. `window_bits` is an option for both
   directions, because permessage-deflate negotiates it.
6. **Output growth.**
   - Streaming calls let the string grow geometrically.
   - One-shot `decompress()` reserves the expected size and inflates in one call. For gzip
     the size is the trailer's ISIZE; otherwise it is 3× the input. The reservation is capped
     by `max_output` and by the 1032:1 deflate limit, so a lying trailer costs no more than
     the caller already accepted.

## Consequences
- Throughput is zlib's, measured with MSVC release on a 3.9 GHz x64, for 1 MiB of text-like
  data:

  | Operation | degitx | zlib called directly |
  |---|---|---|
  | Decompress gzip, one shot | ~640 MiB/s | ~710 MiB/s |
  | Decompress gzip, fed in 4 KiB pieces | ~590 MiB/s | — |
  | Compress gzip, level 6 | ~30 MiB/s | ~30 MiB/s |
  | Compress gzip, level 1 | ~160 MiB/s | — |
  | Write and flush one 200-byte message | ~1.2 µs | — |

  The remaining decompression gap is mostly the newly allocated result string: the
  baseline reuses its buffer.
- `ws` and `http` get everything they need from this API, with no zlib types in their
  headers.
- Not in this stage:
  - preset dictionaries (`Z_NEED_DICT` is reported as corrupt data);
  - gzip header fields (file name, time);
  - Brotli and zstd. They would be separate optional dependencies, added when a consumer
    needs them.
