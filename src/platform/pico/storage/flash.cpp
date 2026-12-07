#include <platform/pico/storage/flash.hpp>
#include <base/min_max.hpp>
#include <platform/pico/board.hpp>
#include <platform/pico/storage/image.hpp>
#include <platform/pico/storage/psram.hpp>
#include <hardware/clocks.h>
#include <pico/bootrom.h>
#include <initializer_list>

#if PICO_RP2040
#include <hardware/structs/pads_qspi.h>
#include <hardware/structs/ssi.h>
#else
#include <hardware/structs/qmi.h>
#endif

namespace mite {

static MITE_COLD_BSS u32 sys_khz;
static MITE_COLD_BSS u32 flash_size;

// A bootrom function, looked up where it's called: GCC may outline the SDK's inline wrappers, even
// into cold code, which runs from flash.
template <typename Fn>
MITE_ALWAYS_INLINE static Fn rom_function(u32 code)
{
    return (Fn)rom_func_lookup_inline(code);
}

// Leaves XIP for the flash's commands
MITE_ALWAYS_INLINE static void exit_xip()
{
    rom_function<rom_flash_exit_xip_fn>(ROM_FUNC_FLASH_EXIT_XIP)();
}

// Sends a command, with its address, dummy and answer bytes, on one line as probe_flash() set it up.
// Returns the last 4 bytes received, the last one in the top byte. Not inlined into cold code, which
// runs from flash.
static u32 __no_inline_not_in_flash_func(command)(std::initializer_list<u8> bytes)
{
    u32 last = 0;
#if PICO_RP2040
    for (u8 b : bytes) {
        ssi_hw->dr0 = b;
    }
    for (size_t i = 0; i < bytes.size(); i++) {
        while (!(ssi_hw->sr & SSI_SR_RFNE_BITS)) {
        }
        last = (last >> 8) | (ssi_hw->dr0 << 24);
    }
#else
    hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS);
    for (u8 b : bytes) {
        qmi_hw->direct_tx = b;
        while (qmi_hw->direct_csr & QMI_DIRECT_CSR_RXEMPTY_BITS) {
        }
        last = (last >> 8) | (qmi_hw->direct_rx << 24);
    }
    hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_ASSERT_CS0N_BITS);
#endif
    return last;
}

// Not inlined into cold code, which runs from flash
static FlashTiming __no_inline_not_in_flash_func(enter_xip)()
{
    // Nearly every chip rates quad reads with 6 wait cycles for 104 MHz. Some reach 133 MHz, but
    // neither the ID nor the SFDP table tells them apart. 1% over lets 315 MHz divide by 3.
    static constexpr u32 MAX_FLASH_KHZ = 105000;
    u32 clkdiv = (sys_khz + MAX_FLASH_KHZ - 1) / MAX_FLASH_KHZ;
    clkdiv = clkdiv < 2 ? 2 : clkdiv;
#if PICO_RP2040
    // As the SDK's boot2_w25q080 (a no_flash image has no boot stage 2): continuous EBh reads. The
    // divider is even, the RX sampling delayed by a cycle.
    clkdiv += clkdiv & 1;
    u32 rxdelay = 1;

    exit_xip();
    pads_qspi_hw->io[0] = (PADS_QSPI_GPIO_QSPI_SCLK_DRIVE_VALUE_8MA << PADS_QSPI_GPIO_QSPI_SCLK_DRIVE_LSB) | PADS_QSPI_GPIO_QSPI_SCLK_SLEWFAST_BITS;
    for (u32 i = 1; i <= 4; i++) {
        hw_clear_bits(&pads_qspi_hw->io[i], PADS_QSPI_GPIO_QSPI_SD0_SCHMITT_BITS);
    }
    ssi_hw->ssienr = 0;
    ssi_hw->baudr = clkdiv;
    ssi_hw->rx_sample_dly = rxdelay;

    // An EBh read with the continuous read mode bits, after which the flash expects only addresses
    static constexpr u32 CONTINUOUS_READ = 0xA0;
    u32 timing = (8 << SSI_SPI_CTRLR0_ADDR_L_LSB) | (4 << SSI_SPI_CTRLR0_WAIT_CYCLES_LSB);
    ssi_hw->ctrlr0 = (SSI_CTRLR0_SPI_FRF_VALUE_QUAD << SSI_CTRLR0_SPI_FRF_LSB) | (31 << SSI_CTRLR0_DFS_32_LSB) | (SSI_CTRLR0_TMOD_VALUE_EEPROM_READ << SSI_CTRLR0_TMOD_LSB);
    ssi_hw->ctrlr1 = 0;
    ssi_hw->spi_ctrlr0 = timing | (SSI_SPI_CTRLR0_INST_L_VALUE_8B << SSI_SPI_CTRLR0_INST_L_LSB) | (SSI_SPI_CTRLR0_TRANS_TYPE_VALUE_1C2A << SSI_SPI_CTRLR0_TRANS_TYPE_LSB);
    ssi_hw->ssienr = 1;
    ssi_hw->dr0 = 0xEB;
    ssi_hw->dr0 = CONTINUOUS_READ;
    while ((ssi_hw->sr & (SSI_SR_TFE_BITS | SSI_SR_BUSY_BITS)) != SSI_SR_TFE_BITS) {
    }
    ssi_hw->ssienr = 0;
    ssi_hw->spi_ctrlr0 = timing | (CONTINUOUS_READ << SSI_SPI_CTRLR0_XIP_CMD_LSB) | (SSI_SPI_CTRLR0_INST_L_VALUE_NONE << SSI_SPI_CTRLR0_INST_L_LSB) | (SSI_SPI_CTRLR0_TRANS_TYPE_VALUE_2C2A << SSI_SPI_CTRLR0_TRANS_TYPE_LSB);
    ssi_hw->ssienr = 1;
#else
    // RX sampling delay in half system clock cycles, about 6.5 ns
    u32 rxdelay = (sys_khz * 13 + 999999) / 1000000;
    rxdelay = rxdelay > 7 ? 7 : rxdelay;

    exit_xip();
    rom_function<rom_flash_select_xip_read_mode_fn>(ROM_FUNC_FLASH_SELECT_XIP_READ_MODE)(BOOTROM_XIP_MODE_EBH_QUAD, (u8)clkdiv);
    qmi_hw->m[0].timing = (qmi_hw->m[0].timing & ~(QMI_M0_TIMING_RXDELAY_BITS | QMI_M0_TIMING_CLKDIV_BITS)) | (rxdelay << QMI_M0_TIMING_RXDELAY_LSB) | (clkdiv << QMI_M0_TIMING_CLKDIV_LSB);
    psram_enter_xip(sys_khz);
#endif
    rom_function<rom_flash_flush_cache_fn>(ROM_FUNC_FLASH_FLUSH_CACHE)();
    return {clkdiv, rxdelay};
}

// Asks the flash its size, and lets it answer on four lines
static void probe_flash()
{
    // Once, unlike the SDK: on the RP2350 it reads OTP, which holds the APB long enough for a DMA write
    // to the PWM waiting there to hold up the video DMA behind it, starving HDMI.
    rom_function<rom_connect_internal_flash_fn>(ROM_FUNC_CONNECT_INTERNAL_FLASH)();
    exit_xip();
#if PICO_RP2040
    ssi_hw->ssienr = 0;
    ssi_hw->baudr = 32; // chips differ in how fast they answer some commands
    ssi_hw->ctrlr0 = (7 << SSI_CTRLR0_DFS_32_LSB) | (SSI_CTRLR0_TMOD_VALUE_TX_AND_RX << SSI_CTRLR0_TMOD_LSB);
    ssi_hw->ssienr = 1;
#else
    hw_set_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_EN_BITS);
#endif

    // The last byte of the JEDEC ID is, by convention, log2 of the size. Out of range, it means
    // something else on that chip, so the board's nominal size is used. XIP reaches the first 16 MiB.
    u32 capacity = command({0x9F, 0, 0, 0}) >> 24;
    flash_size = capacity < 20 || 32 < capacity ? PICO_FLASH_SIZE_BYTES : 1u << min(capacity, (u32)24);

    // Quad reads need the status register's non-volatile QE bit, which turns the write protect and
    // hold pins into data lines. The chip's SFDP table says where it is, from JESD216 version 1.5.
    // Older tables (GigaDevice's, Puya's) leave it out: then it's in status register 2, as on nearly
    // all chips, which some write along with register 1 (01h), others alone (31h).
    auto sfdp = [](u32 addr) {
        return command({0x5A, (u8)(addr >> 16), (u8)(addr >> 8), (u8)addr, 0, 0, 0, 0, 0});
    };
    auto status = [](u8 code) {
        return command({code, 0}) >> 24;
    };
    // Status register 1 and the rest of 2 are cleared, as the SDK's boot2_w25q080 does: that lifts any
    // write protection, and writes no one-time lock bit after a misread
    auto write = [&](std::initializer_list<u8> bytes) {
        command({0x06}); // write enable
        command(bytes);
        while (status(0x05) & 1) { // busy
        }
    };
    u32 requirement = 5; // QE in status register 2, read with 35h
    if (sfdp(0) == 0x50444653 && sfdp(8) >> 24 >= 15) { // "SFDP", a basic table of 15 words or more
        requirement = sfdp((sfdp(12) & 0xFFFFFF) + 14 * 4) >> 20 & 7;
    }
    if (requirement == 1) { // in status register 2, which can't be read
        write({0x01, 0, 0x02});
    } else if (requirement == 2) { // bit 6 of status register 1
        if (!(status(0x05) & 0x40)) {
            write({0x01, 0x40});
        }
    } else if (requirement == 3) { // bit 7 of status register 2, with commands of its own
        if (!(status(0x3F) & 0x80)) {
            write({0x3E, 0x80});
        }
    } else if (requirement != 0 && !(status(0x35) & 0x02)) {
        write({0x01, 0, 0x02});
        if (!(status(0x35) & 0x02)) {
            write({0x31, 0x02});
        }
    }

#if PICO_RP2040
    ssi_hw->ssienr = 0;
#else
    hw_clear_bits(&qmi_hw->direct_csr, QMI_DIRECT_CSR_EN_BITS);
#endif
}

void flash_start()
{
    sys_khz = clock_get_hz(clk_sys) / 1000;
    probe_flash();
    enter_xip();
    psram_start(sys_khz);
}

FlashTiming flash_set_clock(u32 sys_clock_khz)
{
    sys_khz = sys_clock_khz;
    return enter_xip();
}

MITE_COLD u32 rom_cache_start()
{
    return ROM_CACHE_BASE;
}

// Up to the end of flash, below what another program keeps there and the wireless chip firmware
MITE_COLD u32 rom_cache_end()
{
    static_assert(FLASH_RESERVED_END % SECTOR_SIZE == 0);
    u32 end = XIP_BASE + flash_size - FLASH_RESERVED_END;
#if MITE_FEATURE_BLUETOOTH
    end = min(end, WIRELESS_FIRMWARE_BASE);
#endif
    return max(ROM_CACHE_BASE, end);
}

void __no_inline_not_in_flash_func(flash_erase)(u32 addr, u32 size)
{
    exit_xip();
    rom_function<rom_flash_range_erase_fn>(ROM_FUNC_FLASH_RANGE_ERASE)(addr - XIP_BASE, size, 1u << 16, 0xD8); // 64 KiB blocks where aligned
    enter_xip();
}

void __no_inline_not_in_flash_func(flash_program)(u32 addr, Span<const byte> data)
{
    exit_xip();
    rom_function<rom_flash_range_program_fn>(ROM_FUNC_FLASH_RANGE_PROGRAM)(addr - XIP_BASE, reinterpret_cast<const u8*>(data.begin()), data.size());
    enter_xip();
}

} // namespace mite
