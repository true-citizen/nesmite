#pragma once

#include <base/common.hpp>

#ifdef MITE_PICO
#include <hardware/sync.h>
#include <hardware/timer.h>
#else
#error "unsupported chip: add what this file needs from it"
#endif

namespace mite {

// What the code shared by the microcontrollers needs from the chip, inline, as the output waits on
// its hot paths.

// Sleeps until the other core signals an event, or an interrupt
MITE_ALWAYS_INLINE void wait_for_event()
{
    __wfe();
}

// Microseconds since boot, wrapping
MITE_ALWAYS_INLINE u32 time_us()
{
    return time_us_32();
}

// Core 1 code, where its instruction fetches never wait on core 0's accesses: scratch X, a bank
// only core 1 and the DMA use
#define MITE_CORE1_CODE __scratch_x("output")

// Interrupt handlers, by the core that runs them. Flash writes leave interrupts on, so handlers
// stay in RAM, and the build checks that they never call flash: check_irq_calls.py on core 0, and
// check_core1_calls.py on core 1, where they sit in scratch X with the other core 1 code. Neither
// checks the constants they read, which mustn't be in flash either (MITE_COLD_RODATA, strings).
#define MITE_IRQ_ON_CORE0 __not_in_flash("irq")
#define MITE_IRQ_ON_CORE1 __scratch_x("irq")

} // namespace mite
