#pragma once

// Types and compiler attributes for all the code, with no knowledge of the NES or a platform.

#include <cstddef>
#include <cstdint>
#include <cstdlib>

// What mapper code uses from the rest of the program. The firmware builds that code without LTO,
// and its whole-program link drops what LTO doesn't see used, unless a linker plugin reports it
// (RISC-V has none). Clang lacks the attribute, and the firmware is built with GCC.
#ifdef __clang__
#define MITE_MAPPER_API
#else
#define MITE_MAPPER_API __attribute__((externally_visible))
#endif

#ifdef __AVX2__
#define MITE_USE_SIMD
#endif

#define MITE_ALWAYS_INLINE __attribute__((always_inline)) inline

// after a lambda's parameter list
#define MITE_LAMBDA_ALWAYS_INLINE __attribute__((always_inline))

#define MITE_NEVER_INLINE __attribute__((noinline))

// Rarely run (setup, resets, save states): optimized for size, without the hot paths' alignment.
// Never inlined: GCC inlines a function called once even into a hot caller, which on the boards
// would take its code out of flash. GCC also deems a function that unconditionally calls a cold one
// rare, and with it the functions only it calls: entry points of hot loops reached from setup code
// need MITE_HOT.
#define MITE_COLD __attribute__((cold, noinline))
#define MITE_HOT  __attribute__((hot))

#define MITE_STRINGIFY_(x) #x
#define MITE_STRINGIFY(x)  MITE_STRINGIFY_(x)
#define MITE_UNIQUE_NAME   __FILE_NAME__ "." MITE_STRINGIFY(__LINE__)

#ifdef __clang__
#define MITE_NO_REORDER // Clang lacks it, and the firmware is built with GCC
#else
#define MITE_NO_REORDER __attribute__((no_reorder))
#endif

// The tags' sections start with the kind of data they hold (.bss, .data, .rodata): zero-initialized
// ones then take no space in the binaries, and one the firmware's linker script misses still lands
// with its kind.

// Hot data is placed by the source: left alone, GCC orders globals by first use, so unrelated code
// could move them out of reach of a base register. A section is reached from its own bases, the
// first at its start. The tags name the section the data belongs in by its initial value. _ALONE
// gives an array or a large struct a section of its own, so that it takes a register index
// directly, while a file's small globals share one, in their order. Not for inline variables, class
// members included: a whole-program link drops their section. In hot structs, small fields come
// first and arrays last, as the M0+'s loads reach 31, 62 or 124 bytes by size.
#define MITE_HOT_RODATA_ALONE __attribute__((section(".rodata.emu_hot." MITE_UNIQUE_NAME)))
#define MITE_HOT_BSS_ALONE    __attribute__((section(".bss.emu_hot." MITE_UNIQUE_NAME)))
#define MITE_HOT_BSS          __attribute__((section(".bss.emu_hot." __FILE_NAME__))) MITE_NO_REORDER
#define MITE_HOT_DATA         __attribute__((section(".data.emu_hot." __FILE_NAME__))) MITE_NO_REORDER

// Firmware: for data touched a few times per frame at most, placed with the code
#define MITE_COLD_BSS __attribute__((section(".bss.cold")))

// Firmware: for constants read rarely, kept in flash with the cold code.
// Not for inline variables (see the hot data's tags).
#ifdef MITE_MCU
#define MITE_COLD_RODATA __attribute__((section(".rodata.cold." MITE_UNIQUE_NAME)))
#else
#define MITE_COLD_RODATA // on the PC, constants holding pointers need a writable section (relocations)
#endif

// For extern "C" definitions used outside the C++ code (TinyUSB callbacks, names read by
// scripts/device.py): the firmware's link drops or hides everything else main() doesn't reach.
#define MITE_EXPORT __attribute__((externally_visible))

#define MITE_UNREACHABLE __builtin_unreachable()

#ifndef NDEBUG
#define MITE_DEFAULT_UNREACHABLE abort()
#else
#define MITE_DEFAULT_UNREACHABLE MITE_UNREACHABLE
#endif

#define MITE_NOT_COPYABLE(T)               \
    T(const T& other) = delete;            \
    T& operator=(const T& other) = delete; \
    T(T&& other) = delete;                 \
    T& operator=(T&& other) = delete

namespace mite {

using uint = unsigned int;
using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using s8 = int8_t;
using s16 = int16_t;
using s32 = int32_t;
using s64 = int64_t;
using byte = std::byte;

} // namespace mite
