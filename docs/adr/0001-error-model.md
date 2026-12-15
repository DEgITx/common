# 0001. Error model: one Error type, Result<T> mirroring std::expected

Status: Accepted
Date: 2026-12-12

## Context
Every component reports failures. The reference projects disagree: dx uses a templated
`Result<T, E>` with a non-owning message; ii has a `Status` with context; librats mixes `bool`,
error codes and exceptions. Consumers (dxdemon, librats) need one convention they can propagate
across component boundaries without conversions, with enough text for logs, cheap enough for
hot-ish paths, and close to standard C++ so that a move to C++23 `std::expected` stays possible.
Exceptions are not thrown by our code (ARCHITECTURE §2).

## Decision
- One error type, `degitx::Error`, 16 bytes (12 on 32-bit targets): `Errc` category
  (`uint8_t`), `ErrorDomain` of the native code (`none`, `posix`, `win32`, `openssl`, `sqlite`,
  `zlib`), the native code, and an intrusive ref-counted immutable chain of context strings.
  `errno` and Win32 codes are separate domains because both occur on Windows and their numbers
  collide.
- Text is optional and allocated only when attached; OS texts are looked up lazily in
  `message()`. The innermost text is either a description given at construction or derived from
  the native code / category; contexts are prepended with `with_context` in O(1).
- `Result<T>` is not templated on the error type and mirrors the `std::expected<T, Error>` API;
  `Status = Result<void>`. Errors convert implicitly into any `Result`.
- `value()` on an error is a checked failure in every build; `operator*` is debug-checked only.
- Propagation through `DEGITX_TRY`, `DEGITX_TRY_ASSIGN` and the `DEGITX_CO_*` variants.

## Consequences
- Components never define their own error types; domain-specific detail goes into the native
  code and context text. Adding a domain is an enum change in core.
- Branching on errors uses `Errc` only; tests compare `error == Errc::x`.
- `Error` copies are thread-safe (atomic refcount) but not free when a chain exists; hot paths
  must use API vocabulary (`would block`, `need more input`) instead of errors.
- Switching to `std::expected` later means changing `Result` to an alias plus keeping the
  extras (`with_context`, comparisons) as free functions.
