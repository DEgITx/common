#pragma once

// degitx::sys: the operating system, portably. See the individual headers:
//   error.hpp        last_os_error()
//   file.hpp         File, read_file, write_file, write_file_atomic, rename_file, remove_file
//   mapped_file.hpp  MappedFile (read-only)
//   environment.hpp  get_env
//   random.hpp       secure_random, secure_random_u64 (OS CSPRNG)
//   process.hpp      process_id, executable_path
//   thread.hpp       set_current_thread_name, current_thread_id

#include <degitx/sys/environment.hpp>
#include <degitx/sys/error.hpp>
#include <degitx/sys/file.hpp>
#include <degitx/sys/mapped_file.hpp>
#include <degitx/sys/process.hpp>
#include <degitx/sys/random.hpp>
#include <degitx/sys/thread.hpp>
