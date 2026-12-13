# degitx::sys

The operating system, portably: errors, files, mapped files, environment, OS randomness,
process and thread information. Everything OS-specific lives in `src/degitx/sys/platform/`;
public headers include no OS headers.

| Header | Contents |
|---|---|
| `error.hpp` | `last_os_error()` |
| `file.hpp` | `File`, `OpenMode`, `read_file`, `write_file`, `write_file_atomic`, `rename_file`, `remove_file` |
| `mapped_file.hpp` | `MappedFile` (read-only) |
| `environment.hpp` | `get_env` |
| `random.hpp` | `secure_random`, `secure_random_u64` |
| `process.hpp` | `process_id`, `executable_path` |
| `thread.hpp` | `set_current_thread_name`, `current_thread_id` |
| `sys.hpp` | all of the above |

UTF-8 ⇄ UTF-16 conversion is in core (`<degitx/core/utf16.hpp>`). It is pure code, so it is
tested on every platform, not only on Windows.

## Paths and text

- **Paths are UTF-8 strings** (`std::string_view`) on every platform, never
  `std::filesystem::path`.
  - On Windows they are converted to UTF-16 for the `W` functions. A path that is not valid
    UTF-8 is `Errc::invalid_argument`, never a guess in the ANSI code page.
  - On POSIX they are passed through as bytes.
  - An embedded NUL byte is rejected on every platform.
- **Errors carry the OS code, the operation and the path,** e.g.
  `opening 'x.json': No such file or directory (posix 2)`. The `Errc` category comes from
  `errc_from_errno` / `errc_from_win32`, so callers test `error.code() == Errc::not_found` the
  same way everywhere.
- **Environment values** on Windows are read as UTF-16. Windows allows unpaired surrogates
  there, so they are converted lossily (U+FFFD).
- **No setter for the environment.** `setenv` races with every `getenv` in the process,
  including those inside the C library.

## Files

- **Handles.** File handles are not inherited by child processes (`O_CLOEXEC`, non-inheritable
  handles). On Windows, files are opened with all sharing modes, so another process can rename
  or delete an open file, as on POSIX.
- **`OpenMode::append`** maps to `O_APPEND` / `FILE_APPEND_DATA` without `FILE_WRITE_DATA`. Each
  write goes to the end, even with several writers (log files).
- **`read_file`** reads until the end instead of trusting the reported size. Files in `/proc`
  report 0, and a file may grow while it is read. `max_size` bounds memory for untrusted paths.
- **`write_file_atomic`** never leaves a mix of old and new content, for readers or after a
  crash. The steps:
  1. write `<path>.<random>.tmp` in the same directory;
  2. `File::sync()` it;
  3. rename it over the target;
  4. on POSIX, fsync the directory.

  Further details:
  - **Durability.** `File::sync` uses `F_FULLFSYNC` on Apple, where `fsync` stops at the drive
    cache.
  - **Permissions.** On POSIX the permission bits of the replaced file are kept, so a `0600`
    secrets file stays `0600`.
  - **Windows replacement.** It uses `MoveFileExW(MOVEFILE_REPLACE_EXISTING |
    MOVEFILE_WRITE_THROUGH)` rather than `ReplaceFileW`, which fails when the target does not
    exist and has quirks with attributes.
  - **Open targets.** Replacement fails on Windows while another process holds the target open
    without `FILE_SHARE_DELETE`.

## Mapped files

- **Open and close.** The file handle is closed right after mapping. An empty file gives an
  empty mapping, since both OS APIs reject zero-length mappings.
- **Updating a mapped file.** Replace it (`write_file_atomic`); never rewrite it in place:
  - the mapping keeps the old contents after a replacement (tested);
  - truncation by another process makes reads of the lost pages crash (SIGBUS /
    `EXCEPTION_IN_PAGE_ERROR`).

## Randomness, process, threads

- **`secure_random`.** Sources by platform:
  - `BCryptGenRandom` on Windows;
  - `getrandom` on Linux and Android, falling back to `/dev/urandom` on `ENOSYS` / `EPERM` for
    old kernels and seccomp filters;
  - `arc4random_buf` on Apple.

  A failure means the process has no randomness at all, which is a checked failure, not an
  `Error`.
- **`executable_path`** resolves symbolic links on Linux, Android and Apple (`/proc/self/exe`,
  `_NSGetExecutablePath` + `realpath`).
- **Thread names.** Linux and Android keep 15 bytes, Apple 63; names are cut at a UTF-8 boundary.
  Windows uses `SetThreadDescription`.
- **`current_thread_id`** is the id debuggers show: `gettid`, `GetCurrentThreadId` or
  `pthread_threadid_np`.

## Verification

- **Tests** cover:
  - round trips, including binary data and a 1 MiB + 3 byte file;
  - error codes and messages, the size limit, NUL bytes and invalid UTF-8 paths (Windows);
  - non-ASCII paths and every `OpenMode`;
  - atomic replacement with no temporary left behind, and permissions kept (POSIX);
  - a mapping surviving the replacement of its file;
  - `/proc` reads;
  - environment values (non-ASCII, longer than the first buffer);
  - randomness distribution;
  - the executable path, thread ids, and name truncation at a UTF-8 boundary.
- **Where.** Tests run on Windows (MSVC, clang-cl, ASan) and on an Android device; CI runs them on
  Linux and macOS.
- **No benchmarks or fuzz targets:** these are thin wrappers over system calls, and nothing here
  parses untrusted input.

## Not yet

The rest of stage 3 for `sys`:
- `DynamicLibrary`;
- standard directories (config/data/cache/logs, Android/iOS sandboxes);
- `cpu_info()` (features, topology, caches, hybrid cores);
- thread affinity.
