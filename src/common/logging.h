#ifndef VELOSCROLL_LOGGING_H
#define VELOSCROLL_LOGGING_H

#include <string>

namespace veloscroll {

// Mirrors veloscroll._log: prints `msg` to stdout (flushed per line) iff level <= LOG_LEVEL.
// LOG_LEVEL is the applied config value (default 2); apply_values keeps g_log_level in sync.
void set_log_level(int level);
int log_level();
void log(int level, const std::string& msg);

} // namespace veloscroll

#endif // VELOSCROLL_LOGGING_H
