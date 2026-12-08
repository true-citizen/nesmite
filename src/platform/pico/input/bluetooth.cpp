#include <platform/mcu/input/bluetooth.hpp>
#include <base/hash.hpp>
#include <base/log.hpp>
#include <platform/common/storage/data_files.hpp>
#include <platform/mcu/chip.hpp>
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

static constexpr u16 VENDOR_ID_SOURCE_USB = 2; // in a Device ID record or a PnP ID
static constexpr u32 PAIRINGS = 8;
// The chip is polled every 8 ms for connection traffic, and when the game latches the
// controllers for the reports, but at most every 1 ms, as games may latch several times in a row.
// With nothing connected and no pairing under way, polls only wait for a gamepad to connect: every
// 100 ms is enough, and play loses almost nothing.
static constexpr u32 POLL_INTERVAL_US = 8000;
static constexpr u32 LATCH_POLL_INTERVAL_US = 1000;
static constexpr u32 IDLE_POLL_INTERVAL_US = 100'000;
static constexpr u8 INQUIRY_DURATION = 8; // in 1.28 s units
// Pairing may stall with a gamepad that kept a key the board lost: it then starts over. A DualShock 4
// paired after a few such tries, and not with 2 s ones. Pairing takes a few seconds.
static constexpr u32 PAIRING_TIMEOUT_US = 8'000'000;
// A gamepad's class of device: a peripheral, a joystick or a gamepad
static constexpr u32 COD_MAJOR_MASK = 0x1F00;
static constexpr u32 COD_MAJOR_PERIPHERAL = 0x0500;
static constexpr u32 COD_MINOR_JOYSTICK = 0x04;
static constexpr u32 COD_MINOR_GAMEPAD = 0x08;
static constexpr u32 COD_MINOR_KIND_MASK = 0x3C;
// A BLE gamepad in pairing mode advertises connectable, discoverable, with a joystick or gamepad
// appearance
static constexpr u8 ADV_IND = 0;
static constexpr u8 AD_FLAGS_DISCOVERABLE = 0x03;
static constexpr u16 APPEARANCE_JOYSTICK = 0x03C3;
static constexpr u16 APPEARANCE_GAMEPAD = 0x03C4;

// The file of pairings: this header, the pairings, then the FNV-1a hash of all before
static constexpr u32 PAIRINGS_MAGIC = 0x50424D4E; // "NMBP"
static constexpr u16 PAIRINGS_VERSION = 2;

struct PairingsHeader final
{
    u32 magic;
    u16 version;
    u16 count;
};

static constexpr u8 LE_AUTHENTICATED = 1;
static constexpr u8 LE_AUTHORIZED = 2;
static constexpr u8 LE_SECURE_CONNECTION = 4;

// A Classic link key or an LE bond. Each keeps its place, as BTstack holds LE bonds by index.
struct Pairing final
{
    u32 serial; // 0 if unused, else higher for newer pairings: the oldest is replaced when all are taken
    bd_addr_t address;
    u8 address_type; // BD_ADDR_TYPE_ACL for Classic, else that of the LE identity
    u8 key_type; // Classic: link_key_type_t; LE: the key size
    u16 vid; // the gamepad's USB vendor (Device ID or PnP ID), 0 until known
    u16 ediv; // LE: with rand, identifies the key
    u8 rand[8];
    u8 le_flags;
    u8 reserved[3];
    link_key_t key; // LE: the long term key
    sm_key_t irk; // LE: the identity resolving key, zero if none
};
static_assert(sizeof(Pairing) == 60);

// A HID connection over Classic, or an LE connection with its HID service client
struct Link final
{
    bd_addr_t address;
    u16 cid; // HID connection or HID service client, 0 if none (LE: until the service connects)
    bool le; // also before its HID service connects
    hci_con_handle_t handle; // LE
};

struct BluetoothGamepad final
{
    HidLayout layout;
    Link link;
};

// A connection, until its report descriptor and vendor give a gamepad
struct Connection final
{
    Link link;
    bool awaiting_vendor; // Classic: its report descriptor read, until the vendor query
    btstack_context_callback_registration_t sdp_ready; // for that query
};

static struct
{
    bool working;
    u8 links; // open HCI connections
    u32 last_poll_us;
    btstack_packet_callback_registration_t hci_callback;
    btstack_packet_callback_registration_t sm_callback;
    bd_addr_t address;
    bool storage; // pairings are kept, and made, only with it
    bool pairings_changed; // since read or written
    bool auto_connect_due; // the LE bonds changed, or the controller stopped connecting to them
    BluetoothPairing pairing;
    bool pairing_wanted; // between bluetooth_start_pairing() and bluetooth_stop_pairing()
    bd_addr_t new_pairing; // the gamepad given a key since pairing started, even if it asked to pair
    bool pairing_le; // connecting over LE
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
    u8 device_id_record[100];
} bt;

// A Classic pairing
MITE_COLD static Pairing* pairing_of(const bd_addr_t address)
{
    for (Pairing& pairing : bt.pairings) {
        if (pairing.serial != 0 && pairing.address_type == BD_ADDR_TYPE_ACL && bd_addr_cmp(pairing.address, address) == 0) {
            return &pairing;
        }
    }
    return nullptr;
}

MITE_COLD static Pairing* le_pairing_at(int index)
{
    if ((u32)index >= PAIRINGS) {
        return nullptr;
    }
    Pairing& pairing = bt.pairings[index];
    return pairing.serial != 0 && pairing.address_type != BD_ADDR_TYPE_ACL ? &pairing : nullptr;
}

// The bond of an LE connection, once encrypted
MITE_COLD static Pairing* le_pairing_of(hci_con_handle_t handle)
{
    return le_pairing_at(sm_le_device_index(handle));
}

MITE_COLD static void renew_pairing(Pairing& pairing)
{
    u32 newest = 0;
    for (const Pairing& other : bt.pairings) {
        newest = other.serial > newest ? other.serial : newest;
    }
    pairing.serial = newest + 1;
    bt.pairings_changed = true;
}

// A new pairing, in a free place, else that of the oldest
MITE_COLD static Pairing& add_pairing(const bd_addr_t address, u8 address_type)
{
    Pairing* pairing = &bt.pairings[0];
    for (Pairing& other : bt.pairings) {
        pairing = other.serial < pairing->serial ? &other : pairing;
    }
    *pairing = {};
    memcpy(pairing->address, address, sizeof(bd_addr_t));
    pairing->address_type = address_type;
    renew_pairing(*pairing);
    return *pairing;
}

// "mite/bt/<board address>.mbp", as a card may move between boards
MITE_COLD static void pairings_path(char (&path)[32])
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
    for (const Pairing& pairing : bt.pairings) {
        count += pairing.serial != 0 ? 1 : 0;
    }
    char path[32];
    pairings_path(path);
    PairingsHeader header = {PAIRINGS_MAGIC, PAIRINGS_VERSION, (u16)count};
    u32 hash = fnv1a(byte_span(header));
    FileWriter writer(path);
    writer.write(byte_span(header));
    for (const Pairing& pairing : bt.pairings) {
        if (pairing.serial != 0) {
            hash = fnv1a(byte_span(pairing), hash);
            writer.write(byte_span(pairing));
        }
    }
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
MITE_COLD static int db_get_link_key(bd_addr_t address, link_key_t key, link_key_type_t* type)
{
    const Pairing* pairing = pairing_of(address);
    if (!pairing) {
        return 0;
    }
    memcpy(key, pairing->key, sizeof(link_key_t));
    *type = (link_key_type_t)pairing->key_type;
    return 1;
}
// Saved once the connection becomes a gamepad, or ends
MITE_COLD static void db_put_link_key(bd_addr_t address, link_key_t key, link_key_type_t type)
{
    Pairing* pairing = pairing_of(address);
    if (pairing) {
        renew_pairing(*pairing);
    } else {
        pairing = &add_pairing(address, BD_ADDR_TYPE_ACL);
    }
    memcpy(pairing->key, key, sizeof(link_key_t));
    pairing->key_type = (u8)type;
    memcpy(bt.new_pairing, address, sizeof(bd_addr_t));
}
MITE_COLD static void db_delete_link_key(bd_addr_t address)
{
    if (Pairing* pairing = pairing_of(address)) {
        *pairing = {};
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

// BTstack's LE device DB, from the pairings
extern "C" MITE_EXPORT void le_device_db_init()
{
}
extern "C" MITE_EXPORT void le_device_db_set_local_bd_addr(bd_addr_t)
{
}
extern "C" MITE_EXPORT void le_device_db_dump()
{
}
extern "C" MITE_EXPORT int le_device_db_max_count()
{
    return PAIRINGS;
}
extern "C" MITE_EXPORT MITE_COLD int le_device_db_count()
{
    int count = 0;
    for (int i = 0; i < (int)PAIRINGS; i++) {
        count += le_pairing_at(i) ? 1 : 0;
    }
    return count;
}
extern "C" MITE_EXPORT MITE_COLD int le_device_db_add(int address_type, bd_addr_t address, sm_key_t irk)
{
    Pairing& pairing = add_pairing(address, (u8)address_type);
    memcpy(pairing.irk, irk, sizeof(sm_key_t));
    bt.auto_connect_due = true;
    return (int)(&pairing - bt.pairings);
}
extern "C" MITE_EXPORT MITE_COLD void le_device_db_info(int index, int* address_type, bd_addr_t address, sm_key_t irk)
{
    const Pairing* pairing = le_pairing_at(index);
    if (address_type) {
        *address_type = pairing ? pairing->address_type : (int)BD_ADDR_TYPE_UNKNOWN;
    }
    if (pairing && address) {
        memcpy(address, pairing->address, sizeof(bd_addr_t));
    }
    if (pairing && irk) {
        memcpy(irk, pairing->irk, sizeof(sm_key_t));
    }
}
extern "C" MITE_EXPORT MITE_COLD void le_device_db_encryption_set(int index, u16 ediv, u8 rand[8], sm_key_t ltk, int key_size,
    int authenticated, int authorized, int secure_connection)
{
    Pairing* pairing = le_pairing_at(index);
    if (!pairing) {
        return;
    }
    pairing->ediv = ediv;
    memcpy(pairing->rand, rand, sizeof(pairing->rand));
    memcpy(pairing->key, ltk, sizeof(sm_key_t));
    pairing->key_type = (u8)key_size;
    pairing->le_flags = (u8)((authenticated ? LE_AUTHENTICATED : 0) | (authorized ? LE_AUTHORIZED : 0) |
        (secure_connection ? LE_SECURE_CONNECTION : 0));
    renew_pairing(*pairing);
}
extern "C" MITE_EXPORT MITE_COLD void le_device_db_encryption_get(int index, u16* ediv, u8 rand[8], sm_key_t ltk,
    int* key_size, int* authenticated, int* authorized, int* secure_connection)
{
    static constexpr Pairing NONE MITE_COLD_RODATA = {};
    const Pairing* found = le_pairing_at(index);
    const Pairing& pairing = found ? *found : NONE;
    if (ediv) {
        *ediv = pairing.ediv;
    }
    if (rand) {
        memcpy(rand, pairing.rand, sizeof(pairing.rand));
    }
    if (ltk) {
        memcpy(ltk, pairing.key, sizeof(sm_key_t));
    }
    if (key_size) {
        *key_size = pairing.key_type;
    }
    if (authenticated) {
        *authenticated = (pairing.le_flags & LE_AUTHENTICATED) != 0;
    }
    if (authorized) {
        *authorized = (pairing.le_flags & LE_AUTHORIZED) != 0;
    }
    if (secure_connection) {
        *secure_connection = (pairing.le_flags & LE_SECURE_CONNECTION) != 0;
    }
}
extern "C" MITE_EXPORT MITE_COLD void le_device_db_remove(int index)
{
    if (Pairing* pairing = le_pairing_at(index)) {
        *pairing = {};
        bt.pairings_changed = true;
        bt.auto_connect_due = true;
    }
}

static u32 slot_of(u16 cid, bool le)
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && (bt.gamepads[slot].link.cid != cid || bt.gamepads[slot].link.le != le)) {
        slot++;
    }
    return slot;
}

MITE_COLD static u32 le_slot_of(hci_con_handle_t handle)
{
    u32 slot = 0;
    while (slot < GAMEPAD_SLOTS && !(bt.gamepads[slot].link.le && bt.gamepads[slot].link.handle == handle)) {
        slot++;
    }
    return slot;
}

MITE_COLD static Connection* connection_of(u16 cid, bool le)
{
    for (Connection& connection : bt.connections) {
        if (connection.link.cid == cid && connection.link.le == le) {
            return &connection;
        }
    }
    return nullptr;
}

// Not LE, as an LE connection has a cid of 0 until its HID service connects
MITE_COLD static Connection* free_connection()
{
    return connection_of(0, false);
}

// For a gamepad found while searching. A connection is freed once it becomes a gamepad, so only the
// links tell whether two gamepads are connected.
MITE_COLD static Connection* connection_to_pair()
{
    return bt.links < MAX_NR_HCI_CONNECTIONS ? free_connection() : nullptr;
}

MITE_COLD static Connection* le_connection_of(hci_con_handle_t handle)
{
    for (Connection& connection : bt.connections) {
        if (connection.link.le && connection.link.handle == handle) {
            return &connection;
        }
    }
    return nullptr;
}

MITE_COLD static void disconnect(const Link& link)
{
    if (link.le) {
        gap_disconnect(link.handle);
    } else {
        hid_host_disconnect(link.cid);
    }
}

// New gamepads are refused at other times
MITE_COLD static bool accepting_pairings()
{
    return bt.pairing == BLUETOOTH_PAIRING_SEARCHING || bt.pairing == BLUETOOTH_PAIRING_CONNECTING;
}

MITE_COLD static void set_pairing(BluetoothPairing pairing)
{
    bt.pairing = pairing;
    gap_ssp_set_auto_accept(accepting_pairings());
    if (pairing == BLUETOOTH_PAIRING_SEARCHING) {
        gap_inquiry_start(INQUIRY_DURATION);
        gap_start_scan();
    }
}

MITE_COLD static void stop_searching()
{
    gap_inquiry_stop();
    gap_stop_scan();
}

// The controller connects to bonded LE gamepads as they advertise, one at a time: not while pairing one
MITE_COLD static void auto_connect()
{
    bt.auto_connect_due = false;
    if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bt.pairing_le) {
        return;
    }
    gap_whitelist_clear(); // entries added back stay on the controller
    bool bonds = false;
    for (int i = 0; i < (int)PAIRINGS; i++) {
        if (const Pairing* pairing = le_pairing_at(i)) {
            gap_whitelist_add((bd_addr_type_t)pairing->address_type, pairing->address);
            bonds = true;
        }
    }
    if (bonds) {
        gap_connect_with_whitelist();
    } else {
        gap_connect_cancel();
    }
}

MITE_COLD static void start_connecting(bool le)
{
    set_pairing(BLUETOOTH_PAIRING_CONNECTING);
    bt.pairing_le = le;
    bt.connecting_since_us = time_us_32();
    bt.pairing_handle = HCI_CON_HANDLE_INVALID;
    MITE_LOGI("Pairing Bluetooth device %s%s", bd_addr_to_str(bt.pairing_address), le ? " (LE)" : "");
}

// The connection to the gamepad being paired failed, or ended before it was taken
MITE_COLD static void connecting_failed()
{
    set_pairing(bt.pairing_wanted ? BLUETOOTH_PAIRING_SEARCHING : BLUETOOTH_PAIRING_OFF);
    bt.auto_connect_due = true;
}

// The name of the gamepad shown while pairing, from its GAP service
MITE_COLD static void handle_le_name(u8, u16, u8* packet, u16)
{
    if (hci_event_packet_get_type(packet) != GATT_EVENT_CHARACTERISTIC_VALUE_QUERY_RESULT) {
        return;
    }
    u32 slot = le_slot_of(gatt_event_characteristic_value_query_result_get_handle(packet));
    if (slot != GAMEPAD_SLOTS && bd_addr_cmp(bt.gamepads[slot].link.address, bt.pairing_address) == 0) {
        u32 length = gatt_event_characteristic_value_query_result_get_value_length(packet);
        length = length < sizeof(bt.pairing_name) - 1 ? length : sizeof(bt.pairing_name) - 1;
        memcpy(bt.pairing_name, gatt_event_characteristic_value_query_result_get_value(packet), length);
        bt.pairing_name[length] = '\0';
    }
}

// Takes the connection as a gamepad if its report descriptor describes one, with the buttons of its
// vendor
MITE_COLD static void connect_gamepad(Connection& connection, const u8* descriptor, u32 length, u16 vid)
{
    const Link& link = connection.link;
    HidLayout layout;
    if (!hid_find_layout(descriptor, length, vid, layout)) {
        MITE_LOGW("Bluetooth device %s: Not a gamepad", bd_addr_to_str(link.address));
        disconnect(link);
        return;
    }
    // While pairing, the gamepad paired, or one paired before that connects instead, ends the search
    bool found = bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bd_addr_cmp(link.address, bt.pairing_address) == 0;
    bool paired = bt.pairing_wanted && bd_addr_cmp(link.address, bt.new_pairing) == 0;
    if (found || (bt.pairing_wanted && bt.pairing != BLUETOOTH_PAIRING_CONNECTING)) {
        if (bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
            stop_searching();
        }
        if (bd_addr_cmp(link.address, bt.pairing_address) != 0) {
            memcpy(bt.pairing_address, link.address, sizeof(bd_addr_t));
            bt.pairing_name[0] = '\0';
        }
        set_pairing(paired ? BLUETOOTH_PAIRING_PAIRED : BLUETOOTH_PAIRING_CONNECTED);
        if (link.le) {
            gatt_client_read_value_of_characteristics_by_uuid16(handle_le_name, link.handle, 1, 0xFFFF,
                ORG_BLUETOOTH_CHARACTERISTIC_GAP_DEVICE_NAME);
        } else {
            gap_remote_name_request(link.address, 0, 0);
        }
        if (paired) {
            MITE_LOGI("Paired Bluetooth gamepad %s, vendor %04X", bd_addr_to_str(link.address), (uint)vid);
        }
    }
    write_pairings();
    u32 slot = gamepad_claim_slot();
    bt.gamepads[slot] = {layout, link};
    connection.link = {};
    gamepad_connect(slot, BLUETOOTH_ADDRESS);
}

MITE_COLD static void close_gamepad(u32 slot)
{
    bool shown = bt.pairing_wanted && bd_addr_cmp(bt.gamepads[slot].link.address, bt.pairing_address) == 0;
    if (shown && (bt.pairing == BLUETOOTH_PAIRING_PAIRED || bt.pairing == BLUETOOTH_PAIRING_CONNECTED)) {
        set_pairing(BLUETOOTH_PAIRING_DISCONNECTED);
    }
    bt.gamepads[slot] = {};
    gamepad_disconnect(slot);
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
        if (Connection* connection = bt.vendor_query_cid != 0 ? connection_of(bt.vendor_query_cid, false) : nullptr) {
            u16 cid = connection->link.cid;
            u16 vid = bt.vendor_id_source == VENDOR_ID_SOURCE_USB ? bt.vendor_id : 0;
            if (Pairing* pairing = pairing_of(connection->link.address); pairing && vid != pairing->vid) {
                pairing->vid = vid;
                bt.pairings_changed = true;
            }
            connect_gamepad(*connection, hid_descriptor_storage_get_descriptor_data(cid),
                hid_descriptor_storage_get_descriptor_len(cid), vid);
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
    bt.vendor_query_cid = connection.link.cid;
    bt.vendor_id_source = 0;
    bt.vendor_id = 0;
    sdp_client_query_uuid16(handle_vendor_query, connection.link.address, BLUETOOTH_SERVICE_CLASS_PNP_INFORMATION);
}

static void handle_report(u32 slot, const u8* report, u32 length)
{
    if (GamepadState state; slot != GAMEPAD_SLOTS && hid_read_report(bt.gamepads[slot].layout, report, length, state)) {
        gamepad_report(slot, state);
    }
}

MITE_COLD static void handle_hid_event(const u8* packet)
{
    switch (hci_event_hid_meta_get_subevent_code(packet)) {
    case HID_SUBEVENT_INCOMING_CONNECTION: {
        u16 cid = hid_subevent_incoming_connection_get_hid_cid(packet);
        Connection* connection = free_connection();
        if (!connection) {
            hid_host_decline_connection(cid);
            break;
        }
        connection->link.cid = cid;
        hid_subevent_incoming_connection_get_address(packet, connection->link.address);
        hid_host_accept_connection(cid, HID_PROTOCOL_MODE_REPORT);
        break;
    }
    case HID_SUBEVENT_CONNECTION_OPENED:
        if (u8 status = hid_subevent_connection_opened_get_status(packet); status != ERROR_CODE_SUCCESS) {
            MITE_LOGW("Bluetooth connection failed: 0x%02X", (uint)status);
            if (Connection* connection = connection_of(hid_subevent_connection_opened_get_hid_cid(packet), false)) {
                *connection = {};
            }
            if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING) {
                connecting_failed();
            }
            write_pairings();
        }
        break;
    case HID_SUBEVENT_DESCRIPTOR_AVAILABLE: {
        u16 cid = hid_subevent_descriptor_available_get_hid_cid(packet);
        Connection* connection = connection_of(cid, false);
        if (!connection) {
            break;
        }
        const Pairing* pairing = pairing_of(connection->link.address);
        if (hid_subevent_descriptor_available_get_status(packet) != ERROR_CODE_SUCCESS || !pairing) {
            MITE_LOGW("Bluetooth device %s: No report descriptor", bd_addr_to_str(connection->link.address));
            hid_host_disconnect(cid);
        } else if (pairing->vid == 0) { // just paired
            connection->awaiting_vendor = true;
            connection->sdp_ready = {nullptr, query_vendor, connection};
            sdp_client_register_query_callback(&connection->sdp_ready);
        } else {
            connect_gamepad(*connection, hid_descriptor_storage_get_descriptor_data(cid),
                hid_descriptor_storage_get_descriptor_len(cid), pairing->vid);
        }
        break;
    }
    case HID_SUBEVENT_VIRTUAL_CABLE_UNPLUG: { // the gamepad unpairs
        u16 cid = hid_subevent_virtual_cable_unplug_get_hid_cid(packet);
        if (u32 slot = slot_of(cid, false); slot != GAMEPAD_SLOTS) {
            gap_drop_link_key_for_bd_addr(bt.gamepads[slot].link.address);
        }
        hid_host_disconnect(cid);
        break;
    }
    case HID_SUBEVENT_CONNECTION_CLOSED: {
        u16 cid = hid_subevent_connection_closed_get_hid_cid(packet);
        if (Connection* connection = connection_of(cid, false)) {
            connection->link = {};
            connection->awaiting_vendor = false;
        }
        if (u32 slot = slot_of(cid, false); slot != GAMEPAD_SLOTS) {
            close_gamepad(slot);
        }
        write_pairings();
        break;
    }
    }
}

MITE_COLD static void handle_hid_service_connected(const u8* packet)
{
    u16 cid = gattservice_subevent_hid_service_connected_get_hids_cid(packet);
    Connection* connection = connection_of(cid, true);
    if (!connection) {
        return;
    }
    const Pairing* pairing = le_pairing_of(connection->link.handle);
    if (gattservice_subevent_hid_service_connected_get_status(packet) != ERROR_CODE_SUCCESS || !pairing) {
        MITE_LOGW("Bluetooth device %s: No HID service", bd_addr_to_str(connection->link.address));
        gap_disconnect(connection->link.handle);
    } else {
        connect_gamepad(*connection, hids_host_descriptor_storage_get_descriptor_data(cid, 0),
            hids_host_descriptor_storage_get_descriptor_len(cid, 0), pairing->vid);
    }
}

static void handle_hid_service_event(u8, u16, u8* packet, u16)
{
    if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) {
        return;
    }
    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
    case GATTSERVICE_SUBEVENT_HID_REPORT: {
        // the client puts the report ID first, even if the reports have none
        u32 slot = slot_of(gattservice_subevent_hid_report_get_hids_cid(packet), true);
        const u8* report = gattservice_subevent_hid_report_get_report(packet);
        u32 length = gattservice_subevent_hid_report_get_report_len(packet);
        if (slot != GAMEPAD_SLOTS && bt.gamepads[slot].layout.report_id == 0) {
            report++;
            length--;
        }
        handle_report(slot, report, length);
        break;
    }
    case GATTSERVICE_SUBEVENT_HID_SERVICE_CONNECTED:
        handle_hid_service_connected(packet);
        break;
    }
}

MITE_COLD static void open_hid_service(Connection& connection)
{
    if (hids_host_connect(connection.link.handle, handle_hid_service_event, HID_PROTOCOL_MODE_REPORT, &connection.link.cid) !=
        ERROR_CODE_SUCCESS) {
        connection.link.cid = 0;
        gap_disconnect(connection.link.handle);
    }
}

// The PnP ID of a gamepad just paired over LE, for its vendor
MITE_COLD static void handle_le_vendor(u8, u16, u8* packet, u16)
{
    if (hci_event_packet_get_type(packet) != HCI_EVENT_GATTSERVICE_META) {
        return;
    }
    switch (hci_event_gattservice_meta_get_subevent_code(packet)) {
    case GATTSERVICE_SUBEVENT_DEVICE_INFORMATION_PNP_ID: {
        Pairing* pairing = le_pairing_of(gattservice_subevent_device_information_pnp_id_get_con_handle(packet));
        if (pairing && gattservice_subevent_device_information_pnp_id_get_att_status(packet) == ATT_ERROR_SUCCESS &&
            gattservice_subevent_device_information_pnp_id_get_vendor_source_id(packet) == VENDOR_ID_SOURCE_USB) {
            pairing->vid = gattservice_subevent_device_information_pnp_id_get_vendor_id(packet);
            bt.pairings_changed = true;
        }
        break;
    }
    case GATTSERVICE_SUBEVENT_DEVICE_INFORMATION_DONE:
        if (Connection* connection = le_connection_of(gattservice_subevent_device_information_done_get_con_handle(packet))) {
            open_hid_service(*connection);
        }
        break;
    }
}

// Encrypted with its bond: the vendor of a gamepad just paired, then its HID service
MITE_COLD static void handle_le_encrypted(hci_con_handle_t handle)
{
    Connection* connection = le_connection_of(handle);
    const Pairing* pairing = le_pairing_of(handle);
    if (!connection || !pairing) {
        MITE_LOGW("Bluetooth LE device: Not bonded");
        gap_disconnect(handle);
    } else if (pairing->vid != 0 || device_information_service_client_query(handle, handle_le_vendor) != ERROR_CODE_SUCCESS) {
        open_hid_service(*connection);
    }
}

// A gamepad in pairing mode, found while searching: connecting pairs it
MITE_COLD static void handle_inquiry_result(const u8* packet)
{
    u32 cod = gap_event_inquiry_result_get_class_of_device(packet);
    u32 kind = cod & COD_MINOR_KIND_MASK;
    Connection* connection = connection_to_pair();
    if (bt.pairing != BLUETOOTH_PAIRING_SEARCHING || (cod & COD_MAJOR_MASK) != COD_MAJOR_PERIPHERAL ||
        (kind != COD_MINOR_JOYSTICK && kind != COD_MINOR_GAMEPAD) || !connection) {
        return;
    }
    gap_event_inquiry_result_get_bd_addr(packet, bt.pairing_address);
    stop_searching();
    if (hid_host_connect(bt.pairing_address, HID_PROTOCOL_MODE_REPORT, &connection->link.cid) != ERROR_CODE_SUCCESS) {
        connection->link.cid = 0;
        set_pairing(BLUETOOTH_PAIRING_SEARCHING);
        return;
    }
    memcpy(connection->link.address, bt.pairing_address, sizeof(bd_addr_t));
    start_connecting(false);
}

// The same over LE, from its advertisement
MITE_COLD static void handle_advertising_report(const u8* packet)
{
    if (bt.pairing != BLUETOOTH_PAIRING_SEARCHING || gap_event_advertising_report_get_advertising_event_type(packet) != ADV_IND ||
        !connection_to_pair()) {
        return;
    }
    bool discoverable = false;
    u16 appearance = 0;
    ad_context_t context;
    for (ad_iterator_init(&context, gap_event_advertising_report_get_data_length(packet), gap_event_advertising_report_get_data(packet));
        ad_iterator_has_more(&context); ad_iterator_next(&context)) {
        const u8* data = ad_iterator_get_data(&context);
        u8 length = ad_iterator_get_data_len(&context);
        u8 type = ad_iterator_get_data_type(&context);
        if (type == BLUETOOTH_DATA_TYPE_FLAGS && length >= 1) {
            discoverable = (data[0] & AD_FLAGS_DISCOVERABLE) != 0;
        } else if (type == BLUETOOTH_DATA_TYPE_APPEARANCE && length >= 2) {
            appearance = little_endian_read_16(data, 0);
        }
    }
    if (!discoverable || (appearance != APPEARANCE_JOYSTICK && appearance != APPEARANCE_GAMEPAD)) {
        return;
    }
    gap_event_advertising_report_get_address(packet, bt.pairing_address);
    stop_searching();
    gap_connect_cancel(); // connecting to bonded gamepads
    if (gap_connect(bt.pairing_address, (bd_addr_type_t)gap_event_advertising_report_get_address_type(packet)) != ERROR_CODE_SUCCESS) {
        set_pairing(BLUETOOTH_PAIRING_SEARCHING);
        return;
    }
    start_connecting(true);
}

// It pairs, or encrypts with its bond
MITE_COLD static void handle_le_connection(const u8* packet)
{
    if (gap_subevent_le_connection_complete_get_role(packet) != HCI_ROLE_MASTER) {
        return;
    }
    bt.auto_connect_due = true; // the controller stopped connecting
    if (u8 status = gap_subevent_le_connection_complete_get_status(packet); status != ERROR_CODE_SUCCESS) {
        MITE_LOGW("Bluetooth LE connection failed: 0x%02X", (uint)status);
        if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bt.pairing_le) {
            connecting_failed();
        }
        return;
    }
    hci_con_handle_t handle = gap_subevent_le_connection_complete_get_connection_handle(packet);
    bd_addr_t address;
    gap_subevent_le_connection_complete_get_peer_address(packet, address);
    if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bt.pairing_le && bd_addr_cmp(address, bt.pairing_address) == 0) {
        bt.pairing_handle = handle;
    }
    Connection* connection = free_connection();
    if (!connection) {
        gap_disconnect(handle);
        return;
    }
    connection->link = {{}, 0, true, handle};
    memcpy(connection->link.address, address, sizeof(bd_addr_t));
    MITE_LOGI("Bluetooth LE device %s connected, address type %u, interval %u us", bd_addr_to_str(address),
        (uint)gap_subevent_le_connection_complete_get_peer_address_type(packet),
        (uint)gap_subevent_le_connection_complete_get_conn_interval(packet) * 1250);
    sm_request_pairing(handle);
}

MITE_COLD static void handle_le_disconnection(hci_con_handle_t handle)
{
    if (Connection* connection = le_connection_of(handle)) {
        if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && bt.pairing_le &&
            bd_addr_cmp(connection->link.address, bt.pairing_address) == 0) {
            connecting_failed();
        }
        connection->link = {};
    }
    if (u32 slot = le_slot_of(handle); slot != GAMEPAD_SLOTS) {
        close_gamepad(slot);
    }
    write_pairings();
}

MITE_COLD static void handle_event(const u8* packet)
{
    switch (hci_event_packet_get_type(packet)) {
    case HCI_EVENT_HID_META:
        handle_hid_event(packet);
        break;
    case BTSTACK_EVENT_STATE:
        if (btstack_event_state_get_state(packet) == HCI_STATE_WORKING) {
            gap_local_bd_addr(bt.address);
            bt.working = true;
        }
        break;
    case BTSTACK_EVENT_NR_CONNECTIONS_CHANGED: {
        u8 links = btstack_event_nr_connections_changed_get_number_connections(packet);
        // An inquiry reports each gamepad once, so one skipped while two were connected would wait up to
        // 10 s for the next inquiry. Stopping it now starts the next one at once.
        if (bt.links == MAX_NR_HCI_CONNECTIONS && links < bt.links && bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
            gap_inquiry_stop();
        }
        bt.links = links;
        break;
    }
    case GAP_EVENT_INQUIRY_RESULT:
        handle_inquiry_result(packet);
        break;
    case GAP_EVENT_ADVERTISING_REPORT:
        handle_advertising_report(packet);
        break;
    case HCI_EVENT_META_GAP:
        if (hci_event_gap_meta_get_subevent_code(packet) == GAP_SUBEVENT_LE_CONNECTION_COMPLETE) {
            handle_le_connection(packet);
        }
        break;
    case HCI_EVENT_DISCONNECTION_COMPLETE:
        handle_le_disconnection(hci_event_disconnection_complete_get_connection_handle(packet));
        break;
    case SM_EVENT_JUST_WORKS_REQUEST: { // as Classic confirmations
        hci_con_handle_t handle = sm_event_just_works_request_get_handle(packet);
        if (accepting_pairings()) {
            sm_just_works_confirm(handle);
        } else {
            sm_bonding_decline(handle);
        }
        break;
    }
    case SM_EVENT_PAIRING_COMPLETE: {
        hci_con_handle_t handle = sm_event_pairing_complete_get_handle(packet);
        if (u8 status = sm_event_pairing_complete_get_status(packet); status != ERROR_CODE_SUCCESS) {
            MITE_LOGW("Bluetooth LE pairing failed: 0x%02X, reason %u", (uint)status, (uint)sm_event_pairing_complete_get_reason(packet));
            gap_disconnect(handle);
            break;
        }
        if (const Connection* connection = le_connection_of(handle)) {
            memcpy(bt.new_pairing, connection->link.address, sizeof(bd_addr_t));
        }
        handle_le_encrypted(handle);
        break;
    }
    case SM_EVENT_REENCRYPTION_COMPLETE: {
        hci_con_handle_t handle = sm_event_reencryption_complete_get_handle(packet);
        u8 status = sm_event_reencryption_complete_get_status(packet);
        if (status == ERROR_CODE_SUCCESS) {
            handle_le_encrypted(handle);
            break;
        }
        // As with Classic, a gamepad that lost its bond is forgotten
        bd_addr_t address;
        sm_event_reencryption_complete_get_address(packet, address);
        MITE_LOGW("Bluetooth device %s: Encryption failed: 0x%02X", bd_addr_to_str(address), (uint)status);
        if (status == ERROR_CODE_PIN_OR_KEY_MISSING) {
            gap_delete_bonding((bd_addr_type_t)sm_event_reencryption_complete_get_addr_type(packet), address);
            sm_request_pairing(handle);
        } else {
            gap_disconnect(handle);
        }
        break;
    }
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
        // The board forgets a gamepad that has no key for it (e.g. paired with another host since), so
        // that they can pair again. Other failures forget it only while pairing with it, so as not to lose
        // a pairing otherwise.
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

// Classic reports, in RAM: the other events run from flash
static void handle_packet(u8 type, u16, u8* packet, u16)
{
    if (type != HCI_EVENT_PACKET) {
        return;
    }
    if (hci_event_packet_get_type(packet) != HCI_EVENT_HID_META || hci_event_hid_meta_get_subevent_code(packet) != HID_SUBEVENT_REPORT) {
        handle_event(packet);
        return;
    }
    // after the HID header: an input report (DATA)
    const u8* report = hid_subevent_report_get_report(packet);
    u32 length = hid_subevent_report_get_report_len(packet);
    if (length != 0 && report[0] == 0xA1) {
        handle_report(slot_of(hid_subevent_report_get_hid_cid(packet), false), report + 1, length - 1);
    }
}

static u32 poll_interval(bool latch)
{
    return bt.links == 0 && !bt.pairing_wanted ? IDLE_POLL_INTERVAL_US : latch ? LATCH_POLL_INTERVAL_US
                                                                               : POLL_INTERVAL_US;
}

MITE_IRQ_ON_CORE0 static void wake(uint alarm)
{
    hardware_alarm_set_target(alarm, delayed_by_us(get_absolute_time(), poll_interval(false)));
    gamepad_wake();
}

// A pairing that stalls starts over: the connection ending (or an LE connection canceled) fails it,
// and searching resumes
MITE_COLD static void restart_pairing()
{
    if (bt.pairing_handle != HCI_CON_HANDLE_INVALID) {
        MITE_LOGI("Bluetooth device %s: Pairing again", bd_addr_to_str(bt.pairing_address));
        gap_disconnect(bt.pairing_handle);
        bt.pairing_handle = HCI_CON_HANDLE_INVALID;
    } else if (bt.pairing_le) {
        gap_connect_cancel();
    }
    bt.connecting_since_us = time_us_32();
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
    if (bt.auto_connect_due) {
        auto_connect();
    }
    if (bt.pairing == BLUETOOTH_PAIRING_CONNECTING && time_us_32() - bt.connecting_since_us > PAIRING_TIMEOUT_US) {
        restart_pairing();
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
    // BLE: bonding without a passkey
    sm_init();
    sm_set_io_capabilities(IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
    sm_set_authentication_requirements(SM_AUTHREQ_BONDING);
    sm_set_encryption_key_size_range(7, 16);
    bt.sm_callback.callback = handle_packet;
    sm_add_event_handler(&bt.sm_callback);
    gatt_client_init();
    // Classic and LE each get half of the spare driver memory for report descriptors. BTstack writes
    // there only when a gamepad connects, after the chip has started.
    static constexpr u32 DESCRIPTORS_SIZE = CYW43_HCI_SPARE_SIZE / 2;
    u8* descriptors = cyw43_hci_spare();
    hids_host_init(descriptors, DESCRIPTORS_SIZE);
    device_information_service_client_init();
    // Sony gamepads look the host up when they reconnect, and hang up if it has no SDP records
    sdp_init();
    device_id_create_sdp_record(bt.device_id_record, sdp_create_service_record_handle(), DEVICE_ID_VENDOR_ID_SOURCE_BLUETOOTH,
        BLUETOOTH_COMPANY_ID_BLUEKITCHEN_GMBH, 1, 1);
    sdp_register_service(bt.device_id_record);
    hid_host_init(&descriptors[DESCRIPTORS_SIZE], DESCRIPTORS_SIZE);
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
    // LE: scanning half the time (in 0.625 ms units), reports every 7.5 ms, the shortest interval (in
    // 1.25 ms units), and a 5 s supervision timeout (in 10 ms units)
    gap_set_scan_params(0, 96, 48, 0);
    gap_set_connection_parameters(96, 48, 6, 6, 0, 500, 0, 0);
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
        bt.auto_connect_due = true;
    }
    MITE_LOGI("Bluetooth started in %u ms: %s", (uint)((time_us_32() - start) / 1000), bd_addr_to_str(bt.address));
    // signals gamepad_update() when a poll is due, so scanlines don't have to read the slow timer
    u32 alarm = (u32)hardware_alarm_claim_unused(true);
    hardware_alarm_set_callback(alarm, wake);
    hardware_alarm_force_irq(alarm);
}

MITE_COLD void bluetooth_drop(u32 slot)
{
    if (bt.gamepads[slot].link.cid != 0) {
        disconnect(bt.gamepads[slot].link);
        bt.gamepads[slot] = {};
    }
}

bool bluetooth_on()
{
    return bt.working;
}

MITE_COLD u32 bluetooth_gamepad_count()
{
    u32 count = 0;
    for (const BluetoothGamepad& gamepad : bt.gamepads) {
        count += gamepad.link.cid != 0 ? 1 : 0;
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

MITE_COLD void bluetooth_forget_pairings()
{
    if (!bt.storage) {
        return;
    }
    MITE_LOGI("Forgetting the Bluetooth pairings");
    memset(bt.pairings, 0, sizeof(bt.pairings));
    bt.pairings_changed = true;
    bt.auto_connect_due = true;
    write_pairings();
}

MITE_COLD void bluetooth_stop_pairing()
{
    bt.pairing_wanted = false;
    if (bt.pairing == BLUETOOTH_PAIRING_SEARCHING) {
        stop_searching();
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
