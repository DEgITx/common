#pragma once

// degitx::log: leveled, categorized logging with pluggable sinks and optional asynchronous
// delivery. Design and usage: docs/components/log.md.
//
//   category.hpp   Level, Category, DEGITX_LOG_CATEGORY, set_levels, categories
//   sink.hpp       Record, Sink, LineFormat, append_line
//   logger.hpp     DEGITX_LOG_{TRACE,DEBUG,INFO,WARN,ERROR}, add_sink, flush, AsyncLogging
//   sinks.hpp      console_sink, file_sink, logcat_sink, os_log_sink, debug_output_sink

#include <degitx/log/category.hpp>
#include <degitx/log/logger.hpp>
#include <degitx/log/sink.hpp>
#include <degitx/log/sinks.hpp>
