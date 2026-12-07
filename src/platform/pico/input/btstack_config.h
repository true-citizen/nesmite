#pragma once

// BTstack, for HID gamepads over Classic Bluetooth and BLE (bluetooth.cpp; pico_btstack_classic and
// pico_btstack_ble enable them): static pools, no logging

#define ENABLE_LE_CENTRAL
#define HAVE_EMBEDDED_TIME_MS
#define ENABLE_PRINTF_HEXDUMP // needed by the SDK HCI dump, which isn't used

// The CYW43 transport (pico_btstack_hci_transport_cyw43): its packet header, and fewer buffers than
// the chip has, so that its shared bus doesn't overrun
#define HCI_OUTGOING_PRE_BUFFER_SIZE  4
#define HCI_ACL_CHUNK_SIZE_ALIGNMENT  4
#define HCI_ACL_PAYLOAD_SIZE          (1021 + 4)
#define MAX_NR_CONTROLLER_ACL_BUFFERS 3
#define HCI_RESET_RESEND_TIMEOUT_MS   1000

// Two gamepads and a third connecting, which drops the oldest. Over Classic, each with an L2CAP channel
// for control and one for reports, and an SDP query for its report descriptor and vendor; the SDP
// server channel for their queries, its service, and the two HID ones. Over LE, each with a GATT
// client, a HID service client and a Security Manager lookup.
#define MAX_NR_HCI_CONNECTIONS      3
#define MAX_NR_HID_HOST_CONNECTIONS 3
#define MAX_NR_GATT_CLIENTS         3
#define MAX_NR_HIDS_HOSTS           3
#define MAX_NR_SM_LOOKUP_ENTRIES    3
#define MAX_NR_WHITELIST_ENTRIES    8 // bonded gamepads that may connect (PAIRINGS)
#define MAX_NR_L2CAP_SERVICES       3
#define MAX_NR_L2CAP_CHANNELS       8
#define MAX_ATTRIBUTE_VALUE_SIZE    512
#define NVM_NUM_LINK_KEYS           1 // for BTstack's link key store, built by pico_btstack_classic but unused

#define MAX_NR_SERVICE_RECORD_ITEMS               1 // the Device ID record
#define MAX_NR_RFCOMM_MULTIPLEXERS                0
#define MAX_NR_RFCOMM_SERVICES                    0
#define MAX_NR_RFCOMM_CHANNELS                    0
#define MAX_NR_BTSTACK_LINK_KEY_DB_MEMORY_ENTRIES 0
#define MAX_NR_BNEP_SERVICES                      0
#define MAX_NR_BNEP_CHANNELS                      0
#define MAX_NR_HFP_CONNECTIONS                    0
#define MAX_NR_AVDTP_STREAM_ENDPOINTS             0
#define MAX_NR_AVDTP_CONNECTIONS                  0
#define MAX_NR_AVRCP_CONNECTIONS                  0
