#include <platform/pico/host_link.hpp>
#include <base/log.hpp>
#include <pico/stdlib.h>
#include <cstdarg>
#include <cstdio>

namespace mite {

// Runs once per boot, cleared by main(): sits with the code, or on the RP2040 with the output's data, where core
// 0's bank has no room to spare (see ld/).
extern "C" {
MITE_EXPORT __attribute__((section(".bss.cold.output"))) volatile Control device_control;
// read by device.py from the ELF, to refuse a build it can't drive before starting it
MITE_EXPORT extern const u32 control_version = CONTROL_VERSION;
}

void stop(ControlStatus status)
{
    device_control.status = status;
    for (;;) {
        tight_loop_contents();
    }
}

MITE_COLD void fail(const char* format, ...)
{
    auto& ctl = device_control;
    char message[sizeof(ctl.error)];
    va_list args;
    va_start(args, format);
    vsnprintf(message, sizeof(message), format, args);
    va_end(args);
    for (size_t i = 0; i < sizeof(message); i++) {
        ctl.error[i] = message[i];
    }
    MITE_LOGE("%s", message);
    stop(STATUS_ERROR);
}

MITE_COLD void log_output(LogLevel, const char* line, size_t size)
{
    stdio_put_string(line, (int)size, false, true);
}

void wait_for_host(ControlStatus status)
{
    device_control.status = status;
    while (device_control.status == status) {
        tight_loop_contents();
    }
}

} // namespace mite

// replaces newlib's, which would pull in its signal handling
extern "C" MITE_EXPORT MITE_COLD void abort()
{
    mite::fail("abort() called");
}
