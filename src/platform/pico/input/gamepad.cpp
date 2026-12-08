#include <base/log.hpp>
#include <platform/mcu/chip.hpp>
#include <platform/mcu/input/bluetooth.hpp>
#include <platform/mcu/input/gamepad_driver.hpp>
#include <platform/pico/board.hpp>
#include <pico/time.h>
#include <tusb.h>
#ifdef MITE_PIO_USB
#include <hardware/dma.h>
#include <hardware/gpio.h>
#include <hardware/timer.h>
#include <pio_usb.h>
#else
#include <hardware/structs/usb.h>
#include <hardware/structs/usb_dpram.h>
#endif

namespace mite {

// Rather than the gamepad's bInterval (10 ms on the test gamepad), which is only the longest it
// asks for
static constexpr u32 POLL_INTERVAL_MS = 2;

#ifdef MITE_PIO_USB
// TinyUSB numbers the PIO-USB port after the chip's own
static constexpr u8 ROOT_PORT = 1;
#else
static constexpr u8 ROOT_PORT = 0;
#endif

struct Gamepad final
{
    u8 address;
    GamepadState state;
};

static Gamepad gamepads[GAMEPAD_SLOTS];
// The slots of the players, in the order their gamepads connected
static u8 players[GAMEPAD_SLOTS];
static u32 player_count;
static volatile bool events_pending; // set from the USB IRQ, and when a Bluetooth poll is due

extern "C" MITE_EXPORT void tuh_event_hook_cb(u8, u32, bool)
{
    events_pending = true;
}

void gamepad_wake()
{
    events_pending = true;
}

#ifdef MITE_PIO_USB
// The CPU sends the packets of each 1 ms frame itself, in this alarm's IRQ: the start of frame,
// then the pending transfers, waiting for each to end.
MITE_IRQ_ON_CORE0 static void pio_usb_frame(uint alarm)
{
    static absolute_time_t next;
    next = delayed_by_us(next, 1000);
    if (hardware_alarm_set_target(alarm, next)) { // late by a whole frame
        next = make_timeout_time_us(1000);
        hardware_alarm_set_target(alarm, next);
    }
    pio_usb_host_frame();
}
#endif

MITE_COLD void gamepad_start([[maybe_unused]] bool storage)
{
#ifdef MITE_PIO_USB
#ifdef MITE_PIO_USB_POWER_GPIO
    gpio_init(PIO_USB_POWER_GPIO);
    gpio_put(PIO_USB_POWER_GPIO, true);
    gpio_set_dir(PIO_USB_POWER_GPIO, GPIO_OUT);
#endif
    pio_usb_configuration_t config = PIO_USB_DEFAULT_CONFIG;
    config.pin_dp = PIO_USB_GPIO;
    config.pio_tx_num = NUM_PIOS - 1; // all of it
    config.pio_rx_num = NUM_PIOS - 1;
    config.tx_ch = (u8)dma_claim_unused_channel(true); // kept: core 1 may be claiming channels too
    tuh_configure(ROOT_PORT, TUH_CFGID_RPI_PIO_USB_CONFIGURATION, &config);
#endif
#if MITE_FEATURE_BLUETOOTH
    bluetooth_start(storage);
#endif
    static const tusb_rhport_init_t init = {TUSB_ROLE_HOST, TUSB_SPEED_AUTO};
    tusb_init(ROOT_PORT, &init);
#ifdef MITE_PIO_USB
    u32 alarm = (u32)hardware_alarm_claim_unused(true);
    hardware_alarm_set_callback(alarm, pio_usb_frame);
    hardware_alarm_force_irq(alarm);
#endif
}

MITE_NEVER_INLINE void gamepad_update([[maybe_unused]] bool latch)
{
    bool pending = events_pending;
    if (pending) {
        events_pending = false;
        tuh_task();
    }
#if MITE_FEATURE_BLUETOOTH
    if (pending || latch) {
        bluetooth_update(latch);
    }
#endif
}

void gamepad_update_timers()
{
    if (tuh_task_event_ready()) {
        tuh_task();
    }
}

bool gamepad_connected(u32 player)
{
    return player < player_count;
}

const GamepadState& gamepad_state(u32 player)
{
    static constexpr GamepadState NONE = {};
    return player < player_count ? gamepads[players[player]].state : NONE;
}

u32 gamepad_player(u32 slot)
{
    u32 player = 0;
    while (player < player_count && players[player] != slot) {
        player++;
    }
    return player;
}

// Some gamepads (081F:E401) stop sending reports after a bus reset while configured, until power
// cycled
MITE_COLD void gamepad_stop()
{
    static const tusb_control_request_t request = {
        {TUSB_REQ_RCPT_DEVICE, TUSB_REQ_TYPE_STANDARD, TUSB_DIR_OUT}, TUSB_REQ_SET_CONFIGURATION, 0, 0, 0};
    static volatile bool done;
    for (const Gamepad& gamepad : gamepads) {
        if (gamepad.address == 0) {
            continue;
        }
        done = false;
        tuh_xfer_t xfer = {};
        xfer.daddr = gamepad.address;
        xfer.setup = &request;
        xfer.complete_cb = [](tuh_xfer_t*) {
            done = true;
        };
        if (!tuh_control_xfer(&xfer)) {
            continue;
        }
        absolute_time_t deadline = make_timeout_time_ms(100);
        while (!done && !time_reached(deadline)) {
            tuh_task();
        }
    }
}

u32 gamepad_free_slot()
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && gamepads[slot].address != 0) {
        slot++;
    }
    return slot;
}

MITE_COLD u32 gamepad_claim_slot()
{
    u32 slot = gamepad_free_slot();
    if (slot != GAMEPAD_SLOTS) {
        return slot;
    }
    slot = players[0];
    hid_drop(slot);
    xbox_drop(slot);
#if MITE_FEATURE_BLUETOOTH
    bluetooth_drop(slot);
#endif
    gamepad_disconnect(slot);
    return slot;
}

MITE_COLD void gamepad_connect(u32 slot, u8 address)
{
    gamepads[slot] = {address, {}};
    players[player_count++] = (u8)slot;
    if (address == BLUETOOTH_ADDRESS) {
        MITE_LOGI("Bluetooth gamepad connected as player %u", (uint)player_count);
        return;
    }
#ifdef MITE_PIO_USB
    pio_usb_host_set_poll_interval(address, POLL_INTERVAL_MS);
#else
    // The controller polls the device's IN endpoints while armed
    for (u32 i = 0; i < USB_HOST_INTERRUPT_ENDPOINTS; i++) {
        static constexpr u32 INTERVAL_BITS = 0x3FFu << EP_CTRL_HOST_INTERRUPT_INTERVAL_LSB;
        u32 endpoint = usb_hw->int_ep_addr_ctrl[i];
        if ((endpoint & USB_ADDR_ENDP1_ADDRESS_BITS) == address && (endpoint & USB_ADDR_ENDP1_INTEP_DIR_BITS) == 0) {
            io_rw_32& ctrl = usbh_dpram->int_ep_ctrl[i].ctrl;
            ctrl = (ctrl & ~INTERVAL_BITS) | (POLL_INTERVAL_MS - 1) << EP_CTRL_HOST_INTERRUPT_INTERVAL_LSB;
        }
    }
#endif
    u16 vid = 0;
    u16 pid = 0;
    tuh_vid_pid_get(address, &vid, &pid);
    MITE_LOGI("Gamepad %04X:%04X connected as player %u", vid, pid, (uint)player_count);
}

// The players after it move up
MITE_COLD void gamepad_disconnect(u32 slot)
{
    gamepads[slot] = {};
    u32 player = gamepad_player(slot);
    MITE_LOGI("Gamepad of player %u disconnected", (uint)player + 1);
    if (player == player_count) {
        return;
    }
    player_count--;
    for (u32 i = player; i < player_count; i++) {
        players[i] = players[i + 1];
    }
    xbox_show_players();
}

void gamepad_report(u32 slot, const GamepadState& state)
{
    gamepads[slot].state = state;
}

} // namespace mite
