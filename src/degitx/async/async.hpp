#pragma once

// degitx::async: event loops, timers, the thread pool, and coroutines on top of them. See
// docs/components/async.md.

#include <degitx/async/channel.hpp>
#include <degitx/async/clock.hpp>
#include <degitx/async/event_loop.hpp>
#include <degitx/async/loop_thread.hpp>
#include <degitx/async/offload.hpp>
#include <degitx/async/readiness.hpp>
#include <degitx/async/sleep.hpp>
#include <degitx/async/socket_handle.hpp>
#include <degitx/async/stop.hpp>
#include <degitx/async/sync.hpp>
#include <degitx/async/task.hpp>
#include <degitx/async/task_scope.hpp>
#include <degitx/async/thread_pool.hpp>
#include <degitx/async/timeout.hpp>
#include <degitx/async/when.hpp>
