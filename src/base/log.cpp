#include <base/log.hpp>
#include <base/assert.hpp>
#include <base/min_max.hpp>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace mite {

static char log_level_tag(LogLevel level)
{
    switch (level) {
    case LOG_DEBUG:
        return 'D';
    case LOG_INFO:
        return 'I';
    case LOG_WARNING:
        return 'W';
    case LOG_ERROR:
        return 'E';
    case LOG_FATAL:
        return 'F';
    default:
        abort(); // invalid
    }
}

} // namespace mite

namespace mite::detail {

MITE_COLD void log_impl(LogLevel level, const char* format, ...)
{
#ifdef MITE_MCU
    static char s_buf[128];
#else
    static char s_buf[512]; // for messages with long paths
#endif

    // "[<tag>] <str>\n"
    s_buf[0] = '[';
    s_buf[1] = log_level_tag(level);
    s_buf[2] = ']';
    s_buf[3] = ' ';

    va_list args;
    va_start(args, format);
    int len = vsnprintf(s_buf + 4, sizeof(s_buf) - 4, format, args);
    va_end(args);
    if (len < 0) {
        abort(); // formatting error
    }
    size_t size = min(size_t(len) + 4, sizeof(s_buf) - 2); // truncated if too long
    s_buf[size] = '\n';
    log_output(level, s_buf, size + 1);
}

} // namespace mite::detail
