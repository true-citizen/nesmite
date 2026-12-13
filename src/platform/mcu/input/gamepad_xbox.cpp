#include <base/log.hpp>
#include <base/min_max.hpp>
#include <platform/mcu/input/gamepad_driver.hpp>
// clang-format off
#include <tusb.h>
#include <host/usbh_pvt.h>
// clang-format on
#include <cstring>

namespace mite {

// Xbox 360 gamepads and others speaking XInput, and Xbox One / Series gamepads (GIP): vendor
// classes, through our own TinyUSB driver (after Linux's xpad)

static constexpr u8 XBOX360_SUBCLASS = 0x5D;
static constexpr u8 XBOX360_PROTOCOL = 0x01;
static constexpr u8 XBOXONE_SUBCLASS = 0x47;
static constexpr u8 XBOXONE_PROTOCOL = 0xD0;

// The GamepadState buttons of the input reports' 16 button bits
static constexpr u32 XBOX360_BUTTON_MASKS[16] = {GAMEPAD_UP, GAMEPAD_DOWN, GAMEPAD_LEFT, GAMEPAD_RIGHT,
    GAMEPAD_START, GAMEPAD_SELECT, GAMEPAD_L3, GAMEPAD_R3, GAMEPAD_L1, GAMEPAD_R1, GAMEPAD_HOME, 0, GAMEPAD_SOUTH,
    GAMEPAD_EAST, GAMEPAD_WEST, GAMEPAD_NORTH};
static constexpr u32 XBOXONE_BUTTON_MASKS[16] = {0, 0, GAMEPAD_START, GAMEPAD_SELECT, GAMEPAD_SOUTH, GAMEPAD_EAST,
    GAMEPAD_WEST, GAMEPAD_NORTH, GAMEPAD_UP, GAMEPAD_DOWN, GAMEPAD_LEFT, GAMEPAD_RIGHT, GAMEPAD_L1, GAMEPAD_R1,
    GAMEPAD_L3, GAMEPAD_R3};
// Up to the sticks
static constexpr u32 XBOX360_REPORT_SIZE = 14;
static constexpr u32 XBOXONE_REPORT_SIZE = 18;

// Xbox One packets: command, options, sequence number, payload length, payload
static constexpr u8 GIP_ANNOUNCE = 0x02;
static constexpr u8 GIP_INPUT = 0x20;
static constexpr u8 GIP_GUIDE = 0x07; // the Xbox button, to acknowledge
static constexpr u8 GIP_NEEDS_ACK = 0x10; // option
static constexpr u8 GIP_POWER_ON[] = {0x05, 0x20, 0x00, 0x01, 0x00};
// For gamepads used over Bluetooth before
static constexpr u8 GIP_S_INIT[] = {0x05, 0x20, 0x00, 0x0F, 0x06};
// "Authentication done", which some gamepads wait for before sending input
static constexpr u8 GIP_AUTH_DONE[] = {0x06, 0x20, 0x00, 0x02, 0x01, 0x00};
static constexpr u8 GIP_GUIDE_ACK[] = {0x01, 0x20, 0x00, 0x09, 0x00, GIP_GUIDE, 0x20, 0x02, 0, 0, 0, 0, 0};
static constexpr u16 XBOXONE_S_PRODUCTS[] = {0x02EA, 0x0B00}; // One S, Elite Series 2

struct XboxGamepad final
{
    alignas(4) u8 report[64];
    GamepadState state; // the last reported
    u8 packet[sizeof(GIP_GUIDE_ACK)]; // being sent
    u8 address; // of the device whose endpoints these are, 0 if none
    u8 in; // endpoints of the device's Xbox interface, 0 if none
    u8 out; // 0 if none
    u8 in_size;
    bool one; // an Xbox One gamepad
    bool power_pending; // the start-up packets still to send, one at a time
    bool s_init_pending;
    bool auth_pending;
    bool connected; // the slot's gamepad, once configured
    u8 sequence; // of the last packet sent, on Xbox One gamepads
};

static XboxGamepad xboxes[GAMEPAD_SLOTS];

static bool receive(XboxGamepad& xbox)
{
    if (!usbh_edpt_claim(xbox.address, xbox.in)) {
        return false;
    }
    if (!usbh_edpt_xfer(xbox.address, xbox.in, xbox.report, xbox.in_size)) {
        usbh_edpt_release(xbox.address, xbox.in);
        return false;
    }
    return true;
}

// Unless a packet is being sent already
template <size_t SIZE>
static bool send(XboxGamepad& xbox, const u8 (&packet)[SIZE])
{
    static_assert(SIZE <= sizeof(xbox.packet));
    if (xbox.out == 0 || !usbh_edpt_claim(xbox.address, xbox.out)) {
        return false;
    }
    memcpy(xbox.packet, packet, SIZE);
    if (xbox.one) {
        xbox.packet[2] = ++xbox.sequence;
    }
    if (!usbh_edpt_xfer(xbox.address, xbox.out, xbox.packet, SIZE)) {
        usbh_edpt_release(xbox.address, xbox.out);
        return false;
    }
    return true;
}

// The next start-up packet, unless one is being sent: then when that's done
static void send_next(XboxGamepad& xbox)
{
    if (xbox.power_pending) {
        xbox.power_pending = !send(xbox, GIP_POWER_ON);
    } else if (xbox.s_init_pending) {
        xbox.s_init_pending = !send(xbox, GIP_S_INIT);
    } else if (xbox.auth_pending) {
        xbox.auth_pending = !send(xbox, GIP_AUTH_DONE);
    }
}

// Finds the endpoints of the device's first Xbox interface, for the slot claimed (devices are
// enumerated one at a time). Returns the length of its descriptors, 0 if not taken.
MITE_COLD static u16 xbox_open(u8, u8 address, const tusb_desc_interface_t* itf, u16 length)
{
    bool is360 = itf->bInterfaceSubClass == XBOX360_SUBCLASS && itf->bInterfaceProtocol == XBOX360_PROTOCOL;
    bool is_one = itf->bInterfaceSubClass == XBOXONE_SUBCLASS && itf->bInterfaceProtocol == XBOXONE_PROTOCOL;
    if (itf->bInterfaceClass != TUSB_CLASS_VENDOR_SPECIFIC || !(is360 || is_one)) {
        return 0;
    }
    u32 slot = gamepad_claim_slot();
    if (xboxes[slot].in != 0) {
        return 0;
    }
    XboxGamepad& xbox = xboxes[slot];
    const u8* end = reinterpret_cast<const u8*>(itf) + length;
    const u8* desc = tu_desc_next(itf);
    for (; desc < end && tu_desc_type(desc) != TUSB_DESC_INTERFACE; desc = tu_desc_next(desc)) {
        auto endpoint = reinterpret_cast<const tusb_desc_endpoint_t*>(desc);
        if (tu_desc_type(desc) != TUSB_DESC_ENDPOINT || endpoint->bmAttributes.xfer != TUSB_XFER_INTERRUPT || !tuh_edpt_open(address, endpoint)) {
            continue;
        }
        if (tu_edpt_dir(endpoint->bEndpointAddress) == TUSB_DIR_IN) {
            xbox.in = endpoint->bEndpointAddress;
            xbox.in_size = (u8)min((u32)tu_edpt_packet_size(endpoint), (u32)sizeof(xbox.report));
        } else {
            xbox.out = endpoint->bEndpointAddress;
        }
    }
    if (xbox.in == 0) {
        xbox = {};
        return 0;
    }
    xbox.address = address;
    xbox.one = is_one;
    return (u16)(desc - reinterpret_cast<const u8*>(itf));
}

// Lights the player on an Xbox 360 gamepad, flashing first when it connects
MITE_COLD static void show_player(XboxGamepad& xbox, u32 slot, bool flash)
{
    const u8 led[] = {0x01, 0x03, (u8)((flash ? 0x02 : 0x06) + gamepad_player(slot))};
    send(xbox, led);
}

MITE_COLD void xbox_show_players()
{
    for (u32 slot = 0; slot < GAMEPAD_SLOTS; slot++) {
        if (xboxes[slot].connected && !xboxes[slot].one) {
            show_player(xboxes[slot], slot, false);
        }
    }
}

// GAMEPAD_SLOTS if none
static u32 slot_of(u8 address)
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && xboxes[slot].address != address) {
        slot++;
    }
    return slot;
}

// Takes the device as the slot's gamepad, after the endpoints are configured, unless the slot was
// taken meanwhile (by another interface of the device)
MITE_COLD static bool xbox_set_config(u8 address, u8 itf)
{
    u32 slot = slot_of(address);
    if (slot != GAMEPAD_SLOTS) {
        XboxGamepad& xbox = xboxes[slot];
        u16 vid = 0;
        u16 pid = 0;
        tuh_vid_pid_get(address, &vid, &pid);
        if (gamepad_free_slot() != slot) {
            xbox = {};
        } else if (receive(xbox)) {
            if (xbox.one) {
                for (u16 product : XBOXONE_S_PRODUCTS) {
                    xbox.s_init_pending |= vid == VENDOR_MICROSOFT && pid == product;
                }
                xbox.power_pending = true;
                xbox.auth_pending = true;
                send_next(xbox);
            }
            xbox.connected = true;
            gamepad_connect(slot, address);
            if (!xbox.one) {
                show_player(xbox, slot, true);
            }
        } else {
            xbox = {};
            MITE_LOGW("USB device %04X:%04X: No reports", vid, pid);
        }
    }
    usbh_driver_set_config_complete(address, itf);
    return true;
}

static bool xbox_transferred(u8 address, u8 endpoint, xfer_result_t result, u32 length)
{
    u32 slot = slot_of(address);
    if (slot == GAMEPAD_SLOTS) {
        return true;
    }
    XboxGamepad& xbox = xboxes[slot];
    if (endpoint == xbox.out) {
        send_next(xbox);
        return true;
    }
    const u8* report = xbox.report;
    auto read_u16 = [&](u32 at) {
        return (u32)(report[at] | report[at + 1] << 8);
    };
    // The buttons, then the sticks at 16 bits, Y flipped (it points up)
    auto decode = [&](u32 buttons, u32 sticks) {
        auto stick = [&](u32 at) {
            return (s8)report[at + 1];
        };
        xbox.state = {buttons, stick(sticks), (s8)~stick(sticks + 2), stick(sticks + 4), (s8)~stick(sticks + 6)};
        gamepad_report(slot, xbox.state);
    };
    if (result != XFER_RESULT_SUCCESS) {
        length = 0;
    }
    if (!xbox.one) {
        if (report[0] == 0x00 && length >= XBOX360_REPORT_SIZE) {
            // 8-bit triggers
            u32 triggers = gamepad_past(report[4], xbox.state.buttons, GAMEPAD_L2) |
                gamepad_past(report[5], xbox.state.buttons, GAMEPAD_R2);
            decode(gamepad_buttons(read_u16(2), XBOX360_BUTTON_MASKS) | triggers, 6);
        }
    } else if (report[0] == GIP_INPUT && length >= XBOXONE_REPORT_SIZE) {
        // 10-bit triggers, the Xbox button in its own packet
        u32 triggers = gamepad_past(read_u16(6) >> 2, xbox.state.buttons, GAMEPAD_L2) |
            gamepad_past(read_u16(8) >> 2, xbox.state.buttons, GAMEPAD_R2);
        decode(gamepad_buttons(read_u16(4), XBOXONE_BUTTON_MASKS) | triggers | (xbox.state.buttons & GAMEPAD_HOME), 10);
    } else if (report[0] == GIP_ANNOUNCE && length >= 4) {
        xbox.power_pending = true;
        xbox.auth_pending = true;
        send_next(xbox);
    } else if (report[0] == GIP_GUIDE && length >= 5) {
        if ((report[1] & GIP_NEEDS_ACK) != 0) {
            send(xbox, GIP_GUIDE_ACK);
        }
        xbox.state.buttons = (xbox.state.buttons & ~GAMEPAD_HOME) | ((report[4] & 1) != 0 ? GAMEPAD_HOME : 0);
        gamepad_report(slot, xbox.state);
    }
    receive(xbox);
    return true;
}

MITE_COLD void xbox_drop(u32 slot)
{
    if (xboxes[slot].connected) {
        xboxes[slot] = {}; // its transfers end ignored
    }
}

// The device is unplugged, whether it became a gamepad or not
MITE_COLD static void xbox_close(u8 address)
{
    if (u32 slot = slot_of(address); slot != GAMEPAD_SLOTS) {
        if (xboxes[slot].connected) {
            gamepad_disconnect(slot);
        }
        xboxes[slot] = {};
    }
}

// Nothing to set up or tear down
static bool xbox_nothing()
{
    return true;
}

static const usbh_class_driver_t XBOX_DRIVER = {
    "Xbox", xbox_nothing, xbox_nothing, xbox_open, xbox_set_config, xbox_transferred, xbox_close};

extern "C" MITE_EXPORT usbh_class_driver_t const* usbh_app_driver_get_cb(u8* count)
{
    *count = 1;
    return &XBOX_DRIVER;
}

} // namespace mite
