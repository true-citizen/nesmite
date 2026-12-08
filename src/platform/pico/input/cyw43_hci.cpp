#include <platform/pico/input/cyw43_hci.hpp>
#include <base/crc32.hpp>
#include <base/log.hpp>
#include <base/min_max.hpp>
#include <platform/pico/storage/image.hpp>
#include <btstack.h>
#include <hal_cpu.h>
#include <hal_time_ms.h>
#include <hardware/clocks.h>
#include <pico/btstack_chipset_cyw43.h>
#include <pico/cyw43_driver.h>
#include <pico/time.h>
#include <pico/unique_id.h>
#include <cstring>
extern "C" {
#include <cybt_shared_bus_driver.h>
#include <cyw43.h>
#include <cyw43_internal.h>
}

extern "C" mite::u8 __wireless_firmware_start[], __wireless_firmware_end[];

namespace mite {

// The shared bus: a ring buffer each way in the chip RAM, then the ring write and read offsets
// (cybt_shared_bus_driver.c)
static constexpr u32 WLAN_RAM_BASE_REG = 0x18000D68;
static constexpr u32 BT_TO_HOST_RING = 0x1000; // from the RAM base
static constexpr u32 RING_OFFSETS = 0x2000;
static constexpr u32 RING_SIZE = BTSDIO_FWBUF_SIZE;
// The chip's address space, as a 32 KiB window set by three registers (cyw43_ll.c)
static constexpr u32 BACKPLANE_ADDRESS_LOW = 0x1000A;
static constexpr u32 WINDOW_MASK = 0x7FFF;
static constexpr u32 ACCESS_32_BIT = 0x8000;
// Each packet on the ring: its length (3 bytes), its HCI type, its data, padded to 4 bytes
static constexpr u32 HEADER_SIZE = 4;
// BTstack writes events in front of an incoming packet, over the header and this
static constexpr u32 PRE_BUFFER_SIZE = 8;
static_assert(HCI_INCOMING_PRE_BUFFER_SIZE <= PRE_BUFFER_SIZE + HEADER_SIZE);
static constexpr u32 RX_CAPACITY = (HEADER_SIZE + HCI_INCOMING_PACKET_BUFFER_SIZE + 3) & ~3u;

static struct
{
    void (*handler)(u8 type, u8* packet, u16 size);
    u32 ram_base; // 0 until the chip starts
    u32 heap_used; // of the spare memory, as the driver's heap
    u32 signaled; // the read offset the chip was last told of
    alignas(4) u8 rx[PRE_BUFFER_SIZE + RX_CAPACITY];
} hci;

static cyw43_int_t& chip()
{
    return *reinterpret_cast<cyw43_int_t*>(&cyw43_state.cyw43_ll);
}

// Points the window at an address, and keeps it there: the driver moves it back as it needs
static u32 window(u32 address)
{
    cyw43_int_t& self = chip();
    u32 base = address & ~WINDOW_MASK;
    for (u32 i = 3; i-- > 0;) { // high byte first, as the driver does
        u32 shift = 8 * (i + 1);
        if (((base ^ self.cur_backplane_window) >> shift & 0xFF) != 0) {
            cyw43_write_reg_u8(&self, BACKPLANE_FUNCTION, BACKPLANE_ADDRESS_LOW + i, base >> shift & 0xFF);
        }
    }
    self.cur_backplane_window = base;
    return (address & WINDOW_MASK) | ACCESS_32_BIT;
}

// Within a window, at most CYW43_BUS_MAX_BLOCK_SIZE bytes
static void read_chip(u32 address, u8* data, u32 size)
{
    cyw43_read_bytes(&chip(), BACKPLANE_FUNCTION, window(address), size, data);
}

void cyw43_hci_poll()
{
    // Until the ring has no complete packet left, a buffer at a time
    for (;;) {
        u32 offsets[4]; // host to Bluetooth (write, read), Bluetooth to host (write, read)
        read_chip(hci.ram_base + RING_OFFSETS, reinterpret_cast<u8*>(offsets), sizeof(offsets));
        u32 start = offsets[3];
        u32 available = (offsets[2] - start) & (RING_SIZE - 1);
        u32 size = min(available, RX_CAPACITY);
        if (size < HEADER_SIZE) {
            return;
        }
        u8* data = &hci.rx[PRE_BUFFER_SIZE];
        for (u32 done = 0; done < size;) {
            u32 at = (start + done) & (RING_SIZE - 1);
            u32 n = min(min(size - done, (u32)CYW43_BUS_MAX_BLOCK_SIZE), RING_SIZE - at);
            read_chip(hci.ram_base + BT_TO_HOST_RING + at, &data[done], n);
            done += n;
        }
        auto length_at = [&](u32 at) {
            return data[at] | data[at + 1] << 8 | data[at + 2] << 16;
        };
        auto packet_size = [&](u32 at) {
            return HEADER_SIZE + ((length_at(at) + 3) & ~3u);
        };
        u32 used = 0; // the complete packets
        while (used + HEADER_SIZE <= size && used + packet_size(used) <= size) {
            used += packet_size(used);
        }
        // The first packet is incomplete or too large for the buffer. One too large is skipped once it has
        // fully arrived.
        if (used == 0) {
            u32 packet = packet_size(0);
            if (packet <= RX_CAPACITY || (packet > available && packet < RING_SIZE)) {
                return;
            }
            MITE_LOGW("Bluetooth: dropped a packet of %u bytes", (uint)length_at(0));
            used = min(packet, available); // the whole ring if the length is corrupt
        }
        // The ring space back first, as handling a packet may send one. Telling the chip moves the window
        // away and back, so it's told only once a quarter of the ring is free: until then, it may not see
        // the space.
        u32 end = (start + used) & (RING_SIZE - 1);
        cyw43_write_reg_u32(&chip(), BACKPLANE_FUNCTION, window(hci.ram_base + RING_OFFSETS + 12), end);
        if (((end - hci.signaled) & (RING_SIZE - 1)) >= RING_SIZE / 4) {
            hci.signaled = end;
            cybt_toggle_bt_intr();
        }
        // the length first: BTstack may write events over the header
        for (u32 at = 0; at + HEADER_SIZE <= used;) {
            u32 length = length_at(at);
            u32 next = at + packet_size(at);
            if (length <= HCI_INCOMING_PACKET_BUFFER_SIZE) {
                hci.handler(data[at + 3], &data[at + HEADER_SIZE], (u16)length);
            }
            at = next;
        }
        if (used == available) {
            return;
        }
    }
}

// The chip firmware, in its flash area, as device.py or the UF2 writes it
MITE_COLD static bool wireless_firmware_valid()
{
    auto& header = *reinterpret_cast<const WirelessFirmwareHeader*>(WIRELESS_FIRMWARE_BASE);
    u32 size = (u32)(__wireless_firmware_end - __wireless_firmware_start);
    return header.magic == WIRELESS_FIRMWARE_MAGIC && header.size == size &&
        header.crc == crc32(reinterpret_cast<const byte*>(__wireless_firmware_start), size);
}

MITE_COLD bool cyw43_hci_start()
{
    if (!wireless_firmware_valid()) {
        MITE_LOGW("No wireless chip firmware in flash: Bluetooth is off");
        return false;
    }
    // The chip's SPI clock, 2 PIO cycles per bit, at most 50 MHz
    cyw43_set_pio_clkdiv_int_frac8((clock_get_hz(clk_sys) + 99'999'999) / 100'000'000, 0);
    cyw43_init(&cyw43_state);
    return true;
}

MITE_COLD static void transport_init(const void*)
{
}

MITE_COLD static int transport_open()
{
    if (int error = cyw43_bluetooth_hci_init(); error != 0) {
        return error;
    }
    hci.ram_base = cyw43_ll_read_backplane_reg(&cyw43_state.cyw43_ll, WLAN_RAM_BASE_REG);
    // the Wi-Fi address plus one, as the SDK sets it, in case the chip has none
    bd_addr_t address;
    memcpy(address, cyw43_state.mac, sizeof(address));
    address[BD_ADDR_LEN - 1]++;
    hci_set_chipset(btstack_chipset_cyw43_instance());
    hci_set_bd_addr(address);
    return 0;
}

MITE_COLD static int transport_close()
{
    return 0;
}

MITE_COLD static void transport_register_packet_handler(void (*handler)(u8, u8*, u16))
{
    hci.handler = handler;
}

// In front of the packet, room for the header (HCI_OUTGOING_PRE_BUFFER_SIZE)
static int transport_send_packet(u8 type, u8* packet, int size)
{
    u8* buffer = packet - HEADER_SIZE;
    buffer[3] = type;
    return cyw43_bluetooth_hci_write(buffer, (u32)size + HEADER_SIZE);
}

static const hci_transport_t TRANSPORT = {"CYW43", transport_init, transport_open, transport_close,
    transport_register_packet_handler, nullptr, transport_send_packet, nullptr, nullptr, nullptr};

const hci_transport_t* cyw43_hci_transport()
{
    return &TRANSPORT;
}

// Every transfer goes through this driver buffer, but only the chip startup fills it: once the Wi-Fi
// core runs, before the Bluetooth firmware is sent, only Bluetooth transfers remain, in small blocks.
static_assert(CYW43_BUS_MAX_BLOCK_SIZE + CYW43_HCI_SPARE_SIZE <= sizeof(cyw43_int_t::spid_buf));

u8* cyw43_hci_spare()
{
    return &chip().spid_buf[CYW43_BUS_MAX_BLOCK_SIZE];
}

// The driver's allocations, only while it sends the Bluetooth firmware at startup, before any packet:
// two buffers of cybt_shared_bus.c, taken from the spare memory, as the firmware has no heap. Any
// other is a bug.
static constexpr u32 heap_block(u32 size)
{
    return (size + 7) & ~7u;
}
static_assert(heap_block(BTFW_DOWNLOAD_BLK_SIZE + BTFW_SD_ALIGN) + heap_block(BTFW_MAX_STR_LEN) <= CYW43_HCI_SPARE_SIZE);

extern "C" MITE_EXPORT MITE_COLD void* mite_cyw43_malloc(size_t size)
{
    u32 block = heap_block((u32)size);
    if (hci.ram_base != 0 || block > CYW43_HCI_SPARE_SIZE - hci.heap_used) {
        MITE_LOGF("The CYW43 driver allocated %u bytes %s", (uint)size, hci.ram_base != 0 ? "after startup" : "beyond its heap");
        abort();
    }
    void* start = &cyw43_hci_spare()[hci.heap_used];
    hci.heap_used += block;
    return start;
}

extern "C" MITE_EXPORT MITE_COLD void mite_cyw43_free(void*)
{
    hci.heap_used = 0; // both buffers go together
}

// What the driver expects of its environment (cyw43_driver.c of pico_cyw43_driver, without its
// interrupt and its async context): it runs on core 0 alone, from cyw43_hci_poll() and BTstack
extern "C" {
MITE_EXPORT void cyw43_thread_enter()
{
}
MITE_EXPORT void cyw43_thread_exit()
{
}
MITE_EXPORT void cyw43_thread_lock_check()
{
}
MITE_EXPORT MITE_COLD void cyw43_delay_ms(uint32_t ms)
{
    busy_wait_ms(ms);
}
MITE_EXPORT MITE_COLD void cyw43_delay_us(uint32_t us)
{
    busy_wait_us_32(us);
}
MITE_EXPORT MITE_COLD void cyw43_await_background_or_timeout_us(uint32_t us)
{
    busy_wait_us_32(us);
}
// The Wi-Fi poll never runs, nor does its bus sleep
MITE_EXPORT MITE_COLD void cyw43_schedule_internal_poll_dispatch(void (*)())
{
}
MITE_EXPORT MITE_COLD void cyw43_post_poll_hook()
{
}
MITE_EXPORT MITE_COLD void cyw43_bluetooth_hci_process()
{
}
MITE_EXPORT MITE_COLD void cyw43_hal_get_mac(int, uint8_t buf[6])
{
    memcpy(buf, cyw43_state.mac, 6);
}
// No Wi-Fi network
MITE_EXPORT MITE_COLD void cyw43_cb_tcpip_deinit(cyw43_t*, int)
{
}
MITE_EXPORT MITE_COLD void cyw43_cb_tcpip_set_link_up(cyw43_t*, int)
{
}
MITE_EXPORT MITE_COLD void cyw43_cb_tcpip_set_link_down(cyw43_t*, int)
{
}
MITE_EXPORT MITE_COLD void cyw43_cb_process_ethernet(void*, int, size_t, const uint8_t*)
{
}
// If the chip has no address: a local one from the board ID
MITE_EXPORT MITE_COLD void cyw43_hal_generate_laa_mac(int, uint8_t buf[6])
{
    pico_unique_board_id_t id;
    pico_get_unique_board_id(&id);
    memcpy(buf, &id.id[2], 6);
    buf[0] = (u8)((buf[0] & ~1) | 2); // unicast, locally administered
}

// BTstack's embedded run loop
MITE_EXPORT uint32_t hal_time_ms()
{
    return to_ms_since_boot(get_absolute_time());
}
MITE_EXPORT void hal_cpu_disable_irqs()
{
}
MITE_EXPORT void hal_cpu_enable_irqs()
{
}
MITE_EXPORT void hal_cpu_enable_irqs_and_sleep()
{
}
}

} // namespace mite
