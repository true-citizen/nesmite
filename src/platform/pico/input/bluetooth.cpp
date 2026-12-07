#include <platform/mcu/input/bluetooth.hpp>
#include <base/hash.hpp>
#include <base/log.hpp>
#include <platform/common/storage/data_files.hpp>
#include <platform/mcu/input/gamepad_driver.hpp>
#include <platform/mcu/input/hid_report.hpp>
#include <platform/pico/input/cyw43_hci.hpp>
#include <btstack.h>
#include <btstack_run_loop_embedded.h>
#include <hardware/timer.h>
#include <pico/time.h>
#include <cstdio>
#include <cstring>

namespace mite {

static constexpr u16 VENDOR_ID_SOURCE_USB = 2; // in a Device ID record
static constexpr u32 PAIRINGS = 8;
// The chip is polled every 8 ms for connection traffic, and when the game latches the
// controllers for the reports, but at most every 1 ms, as games may latch several times in a row.
// With nothing connected and no pairing under way, polls only wait for a gamepad to connect: every
// 100 ms is enough, and play loses almost nothing.
static constexpr u32 POLL_INTERVAL_US = 8000;
static constexpr u32 LATCH_POLL_INTERVAL_US = 1000;
static constexpr u32 IDLE_POLL_INTERVAL_US = 100'000;
static constexpr u8 INQUIRY_DURATION = 8; // in 1.28 s units
// A gamepad that kept a key for the board, which lost it, may stall pairing: pairing then starts over.
// A DualShock 4 paired after a few such attempts, and not with 2 s ones. Pairing takes a few seconds.
static constexpr u32 PAIRING_TIMEOUT_US = 8'000'000;
// A gamepad's class of device: a peripheral, a joystick or a gamepad
static constexpr u32 COD_MAJOR_MASK = 0x1F00;
static constexpr u32 COD_MAJOR_PERIPHERAL = 0x0500;
static constexpr u32 COD_MINOR_JOYSTICK = 0x04;
static constexpr u32 COD_MINOR_GAMEPAD = 0x08;
static constexpr u32 COD_MINOR_KIND_MASK = 0x3C;

// The file of pairings: this header, the pairings, newest first, then the FNV-1a hash of all before
static constexpr u32 PAIRINGS_MAGIC = 0x50424D4E; // "NMBP"
static constexpr u16 PAIRINGS_VERSION = 1;

struct PairingsHeader final
{
    u32 magic;
    u16 version;
    u16 count;
};

struct Pairing final
{
    bd_addr_t address;
    u8 key_type; // 0 if none (link_key_type_t, never 0)
    u8 reserved;
    u16 vid; // the gamepad's USB vendor (Device ID), 0 until known
    link_key_t key;
};
static_assert(sizeof(Pairing) == 26);

struct BluetoothGamepad final
{
    HidLayout layout;
    u16 cid; // 0 if none
    bd_addr_t address;
};

// A connection, until its report descriptor and vendor give a gamepad
struct Connection final
{
    bd_addr_t address;
    u16 cid; // 0 if none
    bool awaiting_vendor; // its report descriptor read, until the vendor query
    btstack_context_callback_registration_t sdp_ready; // for that query
};

static struct
{
    bool working;
    u8 links; // open HCI connections
    u32 last_poll_us;
    btstack_packet_callback_registration_t hci_callback;
    bd_addr_t address;
    bool storage; // pairings are kept, and made, only with it
    bool pairings_changed; // since read or written
    BluetoothPairing pairing;
    bool pairing_wanted; // between bluetooth_start_pairing() and bluetooth_stop_pairing()
    bd_addr_t new_pairing; // the gamepad given a key since, also if it asked to pair itself
    u32 connecting_since_us;
    hci_con_handle_t pairing_handle; // HCI_CON_HANDLE_INVALID until connected
    bd_addr_t pairing_address; // while connecting to pair, then the gamepad that connected
    char pairing_name[32]; // its name, once known
    u16 vendor_query_cid; // the connection whose vendor is being queried
    u16 vendor_id_source;
    u16 vendor_id;
    u8 attribute[8]; // the attribute being read, as a data element
    BluetoothGamepad gamepads[GAMEPAD_SLOTS];
    Connection connections[MAX_NR_HID_HOST_CONNECTIONS];
    Pairing pairings[PAIRINGS];
    u8 descriptors[MAX_NR_HID_HOST_CONNECTIONS * MAX_ATTRIBUTE_VALUE_SIZE];
    u8 device_id_record[100];
} bt;

static Pairing* pairing_of(const bd_addr_t address)
{
    for (Pairing& pairing : bt.pairings) {
        if (pairing.key_type != 0 && bd_addr_cmp(pairing.address, address) == 0) {
            return &pairing;
        }
    }
    return nullptr;
}

// "mite/bt/<board address>.mbp", as a card may move between boards
static void pairings_path(char (&path)[32])
{
    snprintf(path, sizeof(path), "%s/%02X%02X%02X%02X%02X%02X.mbp", BLUETOOTH_PAIRINGS_DIR, bt.address[0], bt.address[1],
        bt.address[2], bt.address[3], bt.address[4], bt.address[5]);
}

MITE_COLD static void read_pairings()
{
    char path[32];
    pairings_path(path);
    alignas(4) byte data[sizeof(PairingsHeader) + sizeof(bt.pairings) + sizeof(u32)];
    u32 size = 0;
    if (read_file(path, data, size) != IO_OK) {
        return;
    }
    PairingsHeader header = {};
    u32 hash = 0;
    if (size >= sizeof(header) + sizeof(hash) && size <= sizeof(data)) {
        memcpy(&header, data, sizeof(header));
        memcpy(&hash, &data[size - sizeof(hash)], sizeof(hash));
    }
    if (header.magic != PAIRINGS_MAGIC || header.version != PAIRINGS_VERSION || header.count > PAIRINGS ||
        size != sizeof(header) + header.count * sizeof(Pairing) + sizeof(hash) || fnv1a({data, size - sizeof(hash)}) != hash) {
        MITE_LOGW("%s: Not a pairings file of this version", path);
        return;
    }
    memcpy(bt.pairings, &data[sizeof(header)], header.count * sizeof(Pairing));
}

MITE_COLD static void write_pairings()
{
    if (!bt.pairings_changed) {
        return;
    }
    u32 count = 0;
    while (count < PAIRINGS && bt.pairings[count].key_type != 0) {
        count++;
    }
    char path[32];
    pairings_path(path);
    PairingsHeader header = {PAIRINGS_MAGIC, PAIRINGS_VERSION, (u16)count};
    Span<const byte> pairings = {reinterpret_cast<const byte*>(bt.pairings), count * sizeof(Pairing)};
    u32 hash = fnv1a(pairings, fnv1a(byte_span(header)));
    FileWriter writer(path);
    writer.write(byte_span(header));
    writer.write(pairings);
    writer.write(byte_span(hash));
    bt.pairings_changed = writer.close() != IO_OK; // to try again at the next change
}

// BTstack's link keys, from the pairings
static void db_nop()
{
}
static void db_set_local_bd_addr(bd_addr_t)
{
}
static int db_get_link_key(bd_addr_t address, link_key_t key, link_key_type_t* type)
{
    const Pairing* pairing = pairing_of(address);
    if (!pairing) {
        return 0;
    }
    memcpy(key, pairing->key, sizeof(link_key_t));
    *type = (link_key_type_t)pairing->key_type;
    return 1;
}
// A new pairing replaces its previous pairing, else the oldest, and is written once the
// gamepad is known (or gone)
MITE_COLD static void db_put_link_key(bd_addr_t address, link_key_t key, link_key_type_t type)
{
    Pairing* pairing = pairing_of(address);
    if (!pairing) {
        memmove(&bt.pairings[1], &bt.pairings[0], sizeof(bt.pairings) - sizeof(Pairing));
        pairing = &bt.pairings[0];
        *pairing = {};
        memcpy(pairing->address, address, sizeof(bd_addr_t));
    }
    memcpy(pairing->key, key, sizeof(link_key_t));
    pairing->key_type = (u8)type;
    bt.pairings_changed = true;
    memcpy(bt.new_pairing, address, sizeof(bd_addr_t));
}
MITE_COLD static void db_delete_link_key(bd_addr_t address)
{
    if (Pairing* pairing = pairing_of(address)) {
        memmove(pairing, pairing + 1, (size_t)(&bt.pairings[PAIRINGS - 1] - pairing) * sizeof(Pairing));
        bt.pairings[PAIRINGS - 1] = {};
        bt.pairings_changed = true;
    }
}
static int db_iterator_init(btstack_link_key_iterator_t*)
{
    return 0;
}
static int db_iterator_get_next(btstack_link_key_iterator_t*, bd_addr_t, link_key_t, link_key_type_t*)
{
    return 0;
}
static void db_iterator_done(btstack_link_key_iterator_t*)
{
}
static const btstack_link_key_db_t LINK_KEY_DB = {db_nop, db_set_local_bd_addr, db_nop, db_get_link_key, db_put_link_key,
    db_delete_link_key, db_iterator_init, db_iterator_get_next, db_iterator_done};

static u32 slot_of(u16 cid)
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && bt.gamepads[slot].cid != cid) {
        slot++;
    }
    return slot;
}

static Connection* connection_of(u16 cid)
{
    for (Connection& connection : bt.connections) {
        if (connection.cid == cid) {
            return &connection;
        }
    }
    return nullptr;
}

// New gamepads are refused at other times
static bool accepting_pairings()
{
    return bt.pairing == BLUETOOTH_PAIRING_SEARCHING || bt.pairing == BLUETOOTH_PAIRING_CONNECTING;
}

MITE_COLD static void set_pairing(BluetoothPairing pairing)
{
    bt.pairing = pairing;
    gap_ssp_set_auto_accept(accepting_pairings());
    if (pairing == BLUETOOTH_PAIRING_SEARCHING) {
        gap_inquiry_start(INQUIRY_DURATION);
    }
}

// Takes the connection as a gamepad if its report descriptor tells one, with the buttons of its vendor
MITE_COLD static void connect_gamepad(Connection& connection, u16 vid)
{
    u16 cid = connection.cid;
    HidLayout layout;
    if (!hid_find_layout(hid_descriptor_storage_get_descriptor_data(cid), hid_descriptor_storage_get_descriptor_len(cid),
            vid, layout)) {
        MITE_LOGW("Bluetooth device %s: Not a gamepad", bd_addr_to_str(connection.address));
        hid_host_disconnect(cid);
        return;
    }
    // While pairing, the gamepad paired, or one paired before that connects instead, ends the search
    bool found = bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bd_addr_cmp(connection.address, bt.pairing_address) == 0;
    bool paired = bt.pairing_wanted && bd_addr_cmp(connection.address, bt.new_pairing) == 0;
    if (found || (bt.pairing_wanted && bt.pairing != BLUETOOTH_PAIRING_CONNECTING)) {
        if (bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
            gap_inquiry_stop();
        }
        if (bd_addr_cmp(connection.address, bt.pairing_address) != 0) {
            memcpy(bt.pairing_address, connection.address, sizeof(bd_addr_t));
            bt.pairing_name[0] = '\0';
        }
        set_pairing(paired ? BLUETOOTH_PAIRING_PAIRED : BLUETOOTH_PAIRING_CONNECTED);
        gap_remote_name_request(connection.address, 0, 0);
        if (paired) {
            MITE_LOGI("Paired Bluetooth gamepad %s, vendor %04X", bd_addr_to_str(connection.address), (uint)vid);
        }
    }
    write_pairings();
    u32 slot = gamepad_claim_slot();
    bt.gamepads[slot] = {layout, cid, {}};
    memcpy(bt.gamepads[slot].address, connection.address, sizeof(bd_addr_t));
    connection.cid = 0;
    gamepad_connect(slot, BLUETOOTH_ADDRESS);
}

// The gamepad's Device ID record, for its vendor: its attributes come a byte at a time
MITE_COLD static void handle_vendor_query(u8 type, u16, u8* packet, u16)
{
    if (type != HCI_EVENT_PACKET) {
        return;
    }
    switch (hci_event_packet_get_type(packet)) {
    case SDP_EVENT_QUERY_ATTRIBUTE_VALUE: {
        u16 id = sdp_event_query_attribute_byte_get_attribute_id(packet);
        u16 offset = sdp_event_query_attribute_byte_get_data_offset(packet);
        if ((id == BLUETOOTH_ATTRIBUTE_VENDOR_ID || id == BLUETOOTH_ATTRIBUTE_VENDOR_ID_SOURCE) && offset < sizeof(bt.attribute)) {
            bt.attribute[offset] = sdp_event_query_attribute_byte_get_data(packet);
            if (offset + 1u == sdp_event_query_attribute_byte_get_attribute_length(packet)) {
                de_element_get_uint16(bt.attribute, id == BLUETOOTH_ATTRIBUTE_VENDOR_ID ? &bt.vendor_id : &bt.vendor_id_source);
            }
        }
        break;
    }
    case SDP_EVENT_QUERY_COMPLETE:
        if (Connection* connection = bt.vendor_query_cid != 0 ? connection_of(bt.vendor_query_cid) : nullptr) {
            u16 vid = bt.vendor_id_source == VENDOR_ID_SOURCE_USB ? bt.vendor_id : 0;
            if (Pairing* pairing = pairing_of(connection->address); pairing && vid != pairing->vid) {
                pairing->vid = vid;
                bt.pairings_changed = true;
            }
            connect_gamepad(*connection, vid);
        }
        bt.vendor_query_cid = 0;
        break;
    }
}

MITE_COLD static void query_vendor(void* context)
{
    auto& connection = *static_cast<Connection*>(context);
    if (!connection.awaiting_vendor) { // closed meanwhile
        return;
    }
    connection.awaiting_vendor = false;
    bt.vendor_query_cid = connection.cid;
    bt.vendor_id_source = 0;
    bt.vendor_id = 0;
    sdp_client_query_uuid16(handle_vendor_query, connection.address, BLUETOOTH_SERVICE_CLASS_PNP_INFORMATION);
}

static void handle_report(u16 cid, const u8* report, u32 length)
{
    u32 slot = slot_of(cid);
    // after the HID header: an input report (DATA)
    if (slot == GAMEPAD_SLOTS || length == 0 || report[0] != 0xA1) {
        return;
    }
    if (GamepadState state; hid_read_report(bt.gamepads[slot].layout, report + 1, length - 1, state)) {
        gamepad_report(slot, state);
    }
}

MITE_COLD static void handle_hid_event(const u8* packet)
{
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
    case HID_SUBEVENT_INCOMING_CONNECTION: {
        u16 cid = hid_subevent_incoming_connection_get_hid_cid(packet);
        Connection* connection = connection_of(0);
        if (!connection) {
            hid_host_decline_connection(cid);
            break;
        }
        connection->cid = cid;
        hid_subevent_incoming_connection_get_address(packet, connection->address);
        hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
        break;
    }
    case HID_SUBEVENT_CONNECTION_OPENED:
        if (u8 status = hid_subevent_connection_opened_get_status(packet); status != ERROR_CODE_SUCCESS) {
            MITE_LOGW("Bluetooth connection failed: 0x%02X", (uint)status);
            if (Connection* connection = connection_of(hid_subevent_connection_opened_get_hid_cid(packet))) {
                *connection = {};
            }
            if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING) {
                set_pairing(bt.pairing_wanted ? BLUETOOTH_PAIRING_SEARCHING : BLUETOOTH_PAIRING_OFF);
            }
            write_pairings();
        }
        break;
    case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
        Connection* connection = connection_of(hid_subevent_descriptor_available_get_hid_cid(packet));
        if (!connection) {
            break;
        }
        const Pairing* pairing = pairing_of(connection->address);
        if (hid_subevent_descriptor_available_get_status(packet) != ERROR_CODE_SUCCESS || !pairing) {
            MITE_LOGW("Bluetooth device %s: No report descriptor", bd_addr_to_str(connection->address));
            hid_host_disconnect(connection->cid);
        } else if (pairing->vid == 0) { // just paired
            connection->awaiting_vendor = true;
            connection->sdp_ready = {nullptr, query_vendor, connection};
            sdp_client_register_query_callback(&connection->sdp_ready);
        } else {
            connect_gamepad(*connection, pairing->vid);
        }
        break;
    }
    case HID_SUBEVENT_VIRTUAL_CABLE_UNPLUG: { // the gamepad unpairs
        u16 cid = hid_subevent_virtual_cable_unplug_get_hid_cid(packet);
        if (u32 slot = slot_of(cid); slot != GAMEPAD_SLOTS) {
            gap_drop_link_key_for_bd_addr(bt.gamepads[slot].address);
        }
        hid_host_disconnect(cid);
        break;
    }
    case HID_SUBEVENT_CONNECTION_CLOSED: {
        u16 cid = hid_subevent_connection_closed_get_hid_cid(packet);
        if (Connection* connection = connection_of(cid)) {
            connection->cid = 0;
            connection->awaiting_vendor = false;
        }
        if (u32 slot = slot_of(cid); slot != GAMEPAD_SLOTS) {
            bool shown = bt.pairing_wanted && bd_addr_cmp(bt.gamepads[slot].address, bt.pairing_address) == 0;
            if (shown && (bt.pairing == BLUETOOTH_PAIRING_PAIRED || bt.pairing == BLUETOOTH_PAIRING_CONNECTED)) {
                set_pairing(BLUETOOTH_PAIRING_DISCONNECTED);
            }
            bt.gamepads[slot] = {};
            gamepad_disconnect(slot);
        }
        write_pairings();
        break;
    }
    }
}

// A gamepad in pairing mode, found while searching: connecting pairs it
MITE_COLD static void handle_inquiry_result(const u8* packet)
{
    u32 cod = gap_event_inquiry_result_get_class_of_device(packet);
    u32 kind = cod & COD_MINOR_KIND_MASK;
    Connection* connection = connection_of(0);
    if (bt.pairing != BLUETOOTH_PAIRING_SEARCHING || (cod & COD_MAJOR_MASK) != COD_MAJOR_PERIPHERAL ||
        (kind != COD_MINOR_JOYSTICK && kind != COD_MINOR_GAMEPAD) || !connection) {
        return;
    }
    gap_event_inquiry_result_get_bd_addr(packet, bt.pairing_address);
    gap_inquiry_stop();
    if (hid_host_connect(bt.pairing_address, HID_PROTOCOL_MODE_REPORT, &connection->cid) != ERROR_CODE_SUCCESS) {
        connection->cid = 0;
        return;
    }
    memcpy(connection->address, bt.pairing_address, sizeof(bd_addr_t));
    set_pairing(BLUETOOTH_PAIRING_CONNECTING);
    bt.connecting_since_us = time_us_32();
    bt.pairing_handle = HCI_CON_HANDLE_INVALID;
    MITE_LOGI("Pairing Bluetooth device %s", bd_addr_to_str(bt.pairing_address));
}

static void handle_packet(u8 type, u16, u8* packet, u16)
{
    if (type != HCI_EVENT_PACKET) {
        return;
    }
    switch (hci_event_packet_get_type(packet)) {
    case HCI_EVENT_HID_META:
        if (hci_event_hid_meta_get_subevent_code(packet) == HID_SUBEVENT_REPORT) {
            handle_report(hid_subevent_report_get_hid_cid(packet), hid_subevent_report_get_report(packet),
                hid_subevent_report_get_report_len(packet));
        } else {
            handle_hid_event(packet);
        }
        break;
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
            gap_local_bd_addr(bt.address);
            bt.working = true;
        }
        break;
    case BTSTACK_EVENT_NR_CONNECTIONS_CHANGED:
        bt.links = btstack_event_nr_connections_changed_get_number_connections(packet);
        break;
    case GAP_EVENT_INQUIRY_RESULT:
        handle_inquiry_result(packet);
        break;
    case GAP_EVENT_INQUIRY_COMPLETE:
        if (bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
            gap_inquiry_start(INQUIRY_DURATION);
        }
        break;
    case HCI_EVENT_CONNECTION_COMPLETE:
        // Sony gamepads wait for the host to authenticate them, as their consoles do
        if (hci_event_connection_complete_get_status(packet) == ERROR_CODE_SUCCESS) {
            hci_con_handle_t handle = hci_event_connection_complete_get_connection_handle(packet);
            bd_addr_t address;
            hci_event_connection_complete_get_bd_addr(packet, address);
            if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bd_addr_cmp(address, bt.pairing_address) == 0) {
                bt.pairing_handle = handle;
            }
            gap_request_security_level(handle, LEVEL_2);
        }
        break;
    case HCI_EVENT_REMOTE_NAME_REQUEST_COMPLETE: {
        bd_addr_t address;
        hci_event_remote_name_request_complete_get_bd_addr(packet, address);
        if (hci_event_remote_name_request_complete_get_status(packet) == ERROR_CODE_SUCCESS && bd_addr_cmp(address, bt.pairing_address) == 0) {
            snprintf(bt.pairing_name, sizeof(bt.pairing_name), "%s", hci_event_remote_name_request_complete_get_remote_name(packet));
        }
        break;
    }
    case HCI_EVENT_USER_CONFIRMATION_REQUEST: { // BTstack accepts it when pairing (auto-accept)
        if (!accepting_pairings()) {
            bd_addr_t address;
            hci_event_user_confirmation_request_get_bd_addr(packet, address);
            gap_ssp_confirmation_negative(address);
        }
        break;
    }
    case HCI_EVENT_AUTHENTICATION_COMPLETE: {
        // A gamepad that refuses the board's key (e.g. paired with another host since): the board forgets
        // it, so that they can pair again. Unless the gamepad says it has none, only while pairing with it,
        // as other failures shouldn't lose a pairing.
        u8 status = hci_event_authentication_complete_get_status(packet);
        const hci_connection_t* connection = hci_connection_for_handle(hci_event_authentication_complete_get_connection_handle(packet));
        if (status == ERROR_CODE_SUCCESS || !connection) {
            break;
        }
        bd_addr_t address;
        memcpy(address, connection->address, sizeof(address));
        MITE_LOGW("Bluetooth device %s: Authentication failed: 0x%02X", bd_addr_to_str(address), (uint)status);
        bool pairing = bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bd_addr_cmp(address, bt.pairing_address) == 0;
        if (pairing_of(address) && (status == ERROR_CODE_PIN_OR_KEY_MISSING || pairing)) {
            MITE_LOGI("Bluetooth device %s: Forgotten, as it refused its pairing", bd_addr_to_str(address));
            gap_drop_link_key_for_bd_addr(address);
        }
        break;
    }
    case HCI_EVENT_USER_PASSKEY_REQUEST: { // as confirmations
        if (!accepting_pairings()) {
            bd_addr_t address;
            hci_event_user_passkey_request_get_bd_addr(packet, address);
            gap_ssp_passkey_negative(address);
        }
        break;
    }
    case HCI_EVENT_SIMPLE_PAIRING_COMPLETE:
        if (u8 status = hci_event_simple_pairing_complete_get_status(packet); status != ERROR_CODE_SUCCESS) {
            MITE_LOGW("Bluetooth pairing failed: 0x%02X", (uint)status);
        }
        break;
    case HCI_EVENT_PIN_CODE_REQUEST: {
        bd_addr_t address;
        hci_event_pin_code_request_get_bd_addr(packet, address);
        gap_pin_code_negative(address);
        break;
    }
    }
}

static u32 poll_interval(bool latch)
{
    return bt.links == 0 && !bt.pairing_wanted ? IDLE_POLL_INTERVAL_US : latch ? LATCH_POLL_INTERVAL_US
                                                                               : POLL_INTERVAL_US;
}

static void wake(uint alarm)
{
    hardware_alarm_set_target(alarm, delayed_by_us(get_absolute_time(), poll_interval(false)));
    gamepad_wake();
}

MITE_NEVER_INLINE void bluetooth_update(bool latch)
{
    u32 now = time_us_32();
    if (!bt.working || now - bt.last_poll_us < poll_interval(latch)) {
        return;
    }
    bt.last_poll_us = now;
    cyw43_hci_poll();
    // also when a packet was sent: BTstack sends the next after the run loop turns
    btstack_run_loop_embedded_execute_once();
    // the connection ending then fails the HID connection, and searching resumes
    if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bt.pairing_handle != HCI_CON_HANDLE_INVALID &&
        now - bt.connecting_since_us > PAIRING_TIMEOUT_US) {
        MITE_LOGI("Bluetooth device %s: Pairing again", bd_addr_to_str(bt.pairing_address));
        gap_disconnect(bt.pairing_handle);
        bt.pairing_handle = HCI_CON_HANDLE_INVALID;
    }
}

MITE_COLD void bluetooth_start(bool storage)
{
    u32 start = time_us_32();
    if (!cyw43_hci_start()) {
        return;
    }
    btstack_memory_init();
    btstack_run_loop_init(btstack_run_loop_embedded_get_instance());
    hci_init(cyw43_hci_transport(), nullptr);
    hci_set_link_key_db(&LINK_KEY_DB);
    l2cap_init();
    // Sony gamepads look the host up when they reconnect, and hang up if it has no SDP records
    sdp_init();
    device_id_create_sdp_record(bt.device_id_record, sdp_create_service_record_handle(), DEVICE_ID_VENDOR_ID_SOURCE_BLUETOOTH,
        BLUETOOTH_COMPANY_ID_BLUEKITCHEN_GMBH, 1, 1);
    sdp_register_service(bt.device_id_record);
    hid_host_init(bt.descriptors, sizeof(bt.descriptors));
    hid_host_register_packet_handler(handle_packet);
    // no sniff mode, which would delay the reports
    gap_set_default_link_policy_settings(LM_LINK_POLICY_ENABLE_ROLE_SWITCH);
    hci_set_master_slave_policy(HCI_ROLE_MASTER);
    bt.hci_callback.callback = handle_packet;
    hci_add_event_handler(&bt.hci_callback);
    // gamepads may use shorter keys than the BTstack default of 16 bytes
    gap_set_required_encryption_key_size(7);
    // Xbox gamepads reconnect asking for their HID channel before encryption: hold it until then,
    // instead of hanging up as mode 4 does
    gap_set_security_mode(GAP_SECURITY_MODE_2);
    // A gamepad that went out of range reconnects only once its old link is dropped: after 5 s of
    // silence (in 0.625 ms slots), not the default 20 s
    gap_set_link_supervision_timeout(8000);
    gap_ssp_set_auto_accept(false);
    gap_set_page_scan_type(PAGE_SCAN_MODE_INTERLACED); // connects faster
    gap_connectable_control(1);
    if (hci_power_control(HCI_POWER_ON) != 0) {
        MITE_LOGW("The wireless chip didn't start: Bluetooth is off");
        return;
    }
    while (!bt.working && time_us_32() - start < 3'000'000) {
        cyw43_hci_poll();
        btstack_run_loop_embedded_execute_once();
    }
    if (!bt.working) {
        MITE_LOGW("Bluetooth didn't start");
        return;
    }
    bt.storage = storage;
    if (storage) {
        read_pairings();
    }
    MITE_LOGI("Bluetooth started in %u ms: %s", (uint)((time_us_32() - start) / 1000), bd_addr_to_str(bt.address));
    // signals gamepad_update() when a poll is due, so scanlines don't have to read the slow timer
    u32 alarm = (u32)hardware_alarm_claim_unused(true);
    hardware_alarm_set_callback(alarm, wake);
    hardware_alarm_force_irq(alarm);
}

MITE_COLD void bluetooth_drop(u32 slot)
{
    if (u16 cid = bt.gamepads[slot].cid; cid != 0) {
        hid_host_disconnect(cid);
        bt.gamepads[slot] = {};
    }
}

bool bluetooth_on()
{
    return bt.working;
}

u32 bluetooth_gamepad_count()
{
    u32 count = 0;
    for (const BluetoothGamepad& gamepad : bt.gamepads) {
        count += gamepad.cid != 0 ? 1 : 0;
    }
    return count;
}

MITE_COLD void bluetooth_start_pairing()
{
    if (!bt.working || !bt.storage) {
        return;
    }
    bt.pairing_wanted = true;
    // a gamepad still connecting from before goes on pairing
    if (!accepting_pairings()) {
        memset(bt.pairing_address, 0, sizeof(bd_addr_t));
        memset(bt.new_pairing, 0, sizeof(bd_addr_t));
        bt.pairing_name[0] = '\0';
        set_pairing(BLUETOOTH_PAIRING_SEARCHING);
    }
}

MITE_COLD void bluetooth_stop_pairing()
{
    bt.pairing_wanted = false;
    if (bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
        gap_inquiry_stop();
    }
    if (bt.pairing != BLUETOOTH_PAIRING_CONNECTING) {
        set_pairing(BLUETOOTH_PAIRING_OFF);
    }
}

BluetoothPairing bluetooth_pairing()
{
    return bt.pairing;
}

const char* bluetooth_pairing_name()
{
    return bt.pairing_name;
}

} // namespace mite
