#include "logging.h"

#include <cstdio>
#include <mutex>

namespace veloscroll {

static int g_log_level = 2;  // default LOG_LEVEL (matches the code default before any config apply)
static std::mutex g_log_mutex;

void set_log_level(int level) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    g_log_level = level;
}

int log_level() {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    return g_log_level;
}

void log(int level, const std::string& msg) {
    std::lock_guard<std::mutex> lk(g_log_mutex);
    if (level > g_log_level) return;
    std::fputs(msg.c_str(), stdout);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

} // namespace veloscroll
