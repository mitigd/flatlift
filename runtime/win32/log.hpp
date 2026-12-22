/* Diagnostic streams for the C++ host DLLs. LOG_INFO/LOG_DEBUG are emitted only
 * with FL_API_TRACE set; LOG_ERROR always reaches stderr. */
#pragma once
#include <cstdlib>
#include <iostream>

/* Global logging switch, read by diagnostics that their own
 * environment variables already enable (FL_D3D_DIAG). */
inline bool g_loggingEnabled = true;

namespace fl_log {
inline bool verbose() {
    static const bool on = std::getenv("FL_API_TRACE") != nullptr ||
                           std::getenv("FL_LOG") != nullptr;
    return on;
}
}

#define LOG_INFO  if (!fl_log::verbose()) {} else std::clog
#define LOG_DEBUG LOG_INFO
#define LOG_ERROR std::cerr
#define LOG_INFO_ALWAYS std::clog
