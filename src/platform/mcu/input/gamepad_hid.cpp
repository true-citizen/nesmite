#include <base/log.hpp>
#include <platform/mcu/input/gamepad_driver.hpp>
#include <platform/mcu/input/hid_report.hpp>
#include <tusb.h>

namespace mite {

// HID gamepads, through TinyUSB's HID driver

static constexpr u16 VENDOR_SONY = 0x054C;

struct HidGamepad final
{
    HidLayout layout;
    u8 address; // 0 if none
    u8 instance; // of its HID interface
};

static HidGamepad hids[GAMEPAD_SLOTS];

// GAMEPAD_SLOTS if not a gamepad
static u32 slot_of(u8 address, u8 instance)
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && (hids[slot].address != address || hids[slot].instance != instance)) {
        slot++;
    }
    return slot;
}

MITE_COLD void hid_drop(u32 slot)
{
    hids[slot] = {}; // its reports aren't asked for again
}

// Takes each HID interface with a joystick or gamepad collection as a gamepad.
extern "C" MITE_EXPORT MITE_COLD void tuh_hid_mount_cb(u8 address, u8 instance, const u8* desc, u16 length)
{
    u16 vid = 0;
    u16 pid = 0;
    tuh_vid_pid_get(address, &vid, &pid);
    HidGamepad hid = {};
    if (!hid_find_layout(desc, length, vid == VENDOR_SONY, hid.layout)) {
        MITE_LOGI("USB device %04X:%04X: Not a gamepad", vid, pid);
        return;
    }
    if (!tuh_hid_receive_report(address, instance)) {
        MITE_LOGW("USB device %04X:%04X: No reports", vid, pid);
        return;
    }
    hid.address = address;
    hid.instance = instance;
    u32 slot = gamepad_claim_slot();
    hids[slot] = hid;
    gamepad_connect(slot, address);
}

extern "C" MITE_EXPORT MITE_COLD void tuh_hid_umount_cb(u8 address, u8 instance)
{
    if (u32 slot = slot_of(address, instance); slot != GAMEPAD_SLOTS) {
        hids[slot] = {};
        gamepad_disconnect(slot);
    }
}

extern "C" MITE_EXPORT void tuh_hid_report_received_cb(u8 address, u8 instance, const u8* report, u16 length)
{
    u32 slot = slot_of(address, instance);
    if (slot == GAMEPAD_SLOTS) {
        return;
    }
    tuh_hid_receive_report(address, instance);
    if (GamepadState state; hid_read_report(hids[slot].layout, report, length, state)) {
        gamepad_report(slot, state);
    }
}

} // namespace mite
