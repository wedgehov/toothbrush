#include "ble_service.h"

#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_service, LOG_LEVEL_INF);

/* ------------------------------------------------------------------------- */
/* GATT profile                                                              */
/* ------------------------------------------------------------------------- */

/* Custom 128-bit UUIDs for the Toothbrush GATT profile.
 * Service:        a6c5e9f2-7d4b-4a89-ba37-1c5f2ae31100
 * State char:     a6c5e9f2-7d4b-4a89-ba37-1c5f2ae31101  (Read + Notify, 4
 * bytes) Duration char:  a6c5e9f2-7d4b-4a89-ba37-1c5f2ae31103  (Read + Write, 2
 * bytes)
 *
 * The toothbrush is intentionally not remote-controllable over BLE: the
 * physical buttons are the only way to change the running mode or quadrant.
 * The phone is restricted to observing State and configuring the brushing
 * session length via the Duration characteristic.
 */
#define BT_UUID_TB_SERVICE_VAL                                                 \
  BT_UUID_128_ENCODE(0xa6c5e9f2, 0x7d4b, 0x4a89, 0xba37, 0x1c5f2ae31100)
#define BT_UUID_TB_STATE_VAL                                                   \
  BT_UUID_128_ENCODE(0xa6c5e9f2, 0x7d4b, 0x4a89, 0xba37, 0x1c5f2ae31101)
#define BT_UUID_TB_DURATION_VAL                                                \
  BT_UUID_128_ENCODE(0xa6c5e9f2, 0x7d4b, 0x4a89, 0xba37, 0x1c5f2ae31103)

static struct bt_uuid_128 tb_service_uuid =
    BT_UUID_INIT_128(BT_UUID_TB_SERVICE_VAL);
static struct bt_uuid_128 tb_state_uuid =
    BT_UUID_INIT_128(BT_UUID_TB_STATE_VAL);
static struct bt_uuid_128 tb_duration_uuid =
    BT_UUID_INIT_128(BT_UUID_TB_DURATION_VAL);

/* Cached state value, served on Read and broadcast on Notify.
 * Layout (4 bytes, little-endian):
 *   [0] = mode (TB_MODE_*)
 *   [1] = quadrant (1..4)
 *   [2] = elapsed_seconds & 0xff
 *   [3] = elapsed_seconds >> 8
 */
static uint8_t state_value[4] = {TB_MODE_OFF, 1, 0, 0};

/* Brushing session length, in seconds. The phone reads/writes this through
 * the Duration characteristic; app_fsm consults it via
 * ble_get_brushing_duration() at every 1 Hz tick.
 */
#define DURATION_DEFAULT_SECONDS 120
#define DURATION_MIN_SECONDS 30
#define DURATION_MAX_SECONDS 600

static uint16_t brushing_duration_seconds = DURATION_DEFAULT_SECONDS;

uint16_t ble_get_brushing_duration(void) { return brushing_duration_seconds; }

static ssize_t tb_state_read(struct bt_conn *conn,
                             const struct bt_gatt_attr *attr, void *buf,
                             uint16_t len, uint16_t offset) {
  return bt_gatt_attr_read(conn, attr, buf, len, offset, state_value,
                           sizeof(state_value));
}

static ssize_t tb_duration_read(struct bt_conn *conn,
                                const struct bt_gatt_attr *attr, void *buf,
                                uint16_t len, uint16_t offset) {
  uint8_t bytes[2] = {(uint8_t)(brushing_duration_seconds & 0xff),
                      (uint8_t)(brushing_duration_seconds >> 8)};
  return bt_gatt_attr_read(conn, attr, buf, len, offset, bytes, sizeof(bytes));
}

static ssize_t tb_duration_write(struct bt_conn *conn,
                                 const struct bt_gatt_attr *attr,
                                 const void *buf, uint16_t len, uint16_t offset,
                                 uint8_t flags) {
  ARG_UNUSED(conn);
  ARG_UNUSED(attr);
  ARG_UNUSED(flags);

  if (offset != 0 || len != 2) {
    return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
  }

  const uint8_t *b = (const uint8_t *)buf;
  uint16_t value = (uint16_t)b[0] | ((uint16_t)b[1] << 8);

  /* Clamp to a sensible window so a malformed app cannot configure a 0 s or
   * 18-hour brushing session.
   */
  if (value < DURATION_MIN_SECONDS || value > DURATION_MAX_SECONDS) {
    LOG_WRN("Rejected brushing duration %u s (allowed %u..%u)", value,
            DURATION_MIN_SECONDS, DURATION_MAX_SECONDS);
    return BT_GATT_ERR(BT_ATT_ERR_VALUE_NOT_ALLOWED);
  }

  brushing_duration_seconds = value;
  LOG_INF("Brushing duration set to %u s", value);
  return len;
}

static void tb_state_ccc_changed(const struct bt_gatt_attr *attr,
                                 uint16_t value) {
  ARG_UNUSED(attr);
  LOG_INF("State CCC changed: %s", (value == BT_GATT_CCC_NOTIFY)
                                       ? "notifications enabled"
                                       : "notifications disabled");
}

/* clang-format off */
BT_GATT_SERVICE_DEFINE(tb_svc,
    BT_GATT_PRIMARY_SERVICE(&tb_service_uuid),
    BT_GATT_CHARACTERISTIC(&tb_state_uuid.uuid,
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_READ,
                           tb_state_read, NULL, state_value),
    BT_GATT_CCC(tb_state_ccc_changed,
                BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
    BT_GATT_CUD("Toothbrush State", BT_GATT_PERM_READ),
    BT_GATT_CHARACTERISTIC(&tb_duration_uuid.uuid,
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE,
                           BT_GATT_PERM_READ | BT_GATT_PERM_WRITE,
                           tb_duration_read, tb_duration_write, NULL),
    BT_GATT_CUD("Brushing Duration (s)", BT_GATT_PERM_READ),
);
/* clang-format on */

/* Attribute layout inside tb_svc.attrs[]:
 *   [0] primary service
 *   [1] state characteristic declaration
 *   [2] state value                  <-- STATE_VALUE_ATTR
 *   [3] state CCC (0x2902)
 *   [4] state CUD (0x2901, "Toothbrush State")
 *   [5] duration characteristic declaration
 *   [6] duration value
 *   [7] duration CUD (0x2901, "Brushing Duration (s)")
 *
 * Note: only standard Write (with response) is exposed on the Duration
 * characteristic; Write-Without-Response is intentionally omitted so the
 * phone is forced to wait for an ACK before updating its UI, keeping the
 * app's local state in sync with the toothbrush.
 *
 * The CUD descriptors are read-only strings the central can fetch to label
 * each characteristic in its UI; they do not affect the notify/write paths.
 */
#define STATE_VALUE_ATTR (&tb_svc.attrs[2])

void ble_publish_state(uint8_t mode, uint8_t quadrant,
                       uint16_t elapsed_seconds) {
  state_value[0] = mode;
  state_value[1] = quadrant;
  state_value[2] = (uint8_t)(elapsed_seconds & 0xff);
  state_value[3] = (uint8_t)(elapsed_seconds >> 8);

  int err =
      bt_gatt_notify(NULL, STATE_VALUE_ATTR, state_value, sizeof(state_value));
  /* -ENOTCONN simply means no central is subscribed; that's fine. */
  if (err && err != -ENOTCONN) {
    LOG_WRN("bt_gatt_notify failed: %d", err);
  }
}

/* ------------------------------------------------------------------------- */
/* BLE FSM: ADVERTISING <-> CONNECTED                                        */
/* ------------------------------------------------------------------------- */

static const struct bt_data ad[] = {
    BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
    BT_DATA(BT_DATA_NAME_COMPLETE, "Toothbrush", 10),
};

static const struct bt_data sd[] = {
    BT_DATA_BYTES(BT_DATA_UUID128_ALL, BT_UUID_TB_SERVICE_VAL),
};

enum ble_state_index {
  BLE_STATE_ADVERTISING,
  BLE_STATE_CONNECTED,
};

static const struct smf_state ble_states[];

struct ble_fsm my_ble_fsm;

static void ble_advertising_entry(void *o) {
  ARG_UNUSED(o);

  /* Zephyr stops advertising automatically when a peripheral connection
   * is established. We re-arm the radio every time we (re-)enter this
   * state, so re-advertising after a disconnect is automatic.
   */
  int err = bt_le_adv_start(BT_LE_ADV_CONN_FAST_1, ad, ARRAY_SIZE(ad), sd,
                            ARRAY_SIZE(sd));
  if (err == -EALREADY) {
    /* Already advertising (e.g. very first boot path) -- nothing to do. */
    return;
  }
  if (err) {
    LOG_ERR("bt_le_adv_start failed: %d", err);
    return;
  }
  LOG_INF("Advertising as 'Toothbrush'");
}

static enum smf_state_result ble_advertising_run(void *o) {
  struct ble_fsm *fsm = (struct ble_fsm *)o;
  if (fsm->current_event == BLE_EVT_CONNECTED) {
    smf_set_state(SMF_CTX(fsm), &ble_states[BLE_STATE_CONNECTED]);
  }
  return SMF_EVENT_HANDLED;
}

static void ble_connected_entry(void *o) {
  ARG_UNUSED(o);
  LOG_INF("BLE central connected; advertising paused");
}

static enum smf_state_result ble_connected_run(void *o) {
  struct ble_fsm *fsm = (struct ble_fsm *)o;
  if (fsm->current_event == BLE_EVT_DISCONNECTED) {
    smf_set_state(SMF_CTX(fsm), &ble_states[BLE_STATE_ADVERTISING]);
  }
  return SMF_EVENT_HANDLED;
}

static const struct smf_state ble_states[] = {
    [BLE_STATE_ADVERTISING] = SMF_CREATE_STATE(
        ble_advertising_entry, ble_advertising_run, NULL, NULL, NULL),
    [BLE_STATE_CONNECTED] = SMF_CREATE_STATE(
        ble_connected_entry, ble_connected_run, NULL, NULL, NULL),
};

/* ------------------------------------------------------------------------- */
/* Zephyr connection callbacks: produce events for the FSM                   */
/* ------------------------------------------------------------------------- */

static void connected(struct bt_conn *conn, uint8_t err) {
  ARG_UNUSED(conn);
  if (err) {
    LOG_ERR("Connection failed: 0x%02x", err);
    return;
  }
  enum ble_event_type ev = BLE_EVT_CONNECTED;
  if (k_msgq_put(&ble_event_q, &ev, K_NO_WAIT) != 0) {
    LOG_WRN("ble_event_q full; dropped CONNECTED");
  }
}

static void disconnected(struct bt_conn *conn, uint8_t reason) {
  ARG_UNUSED(conn);
  LOG_INF("Disconnect (reason 0x%02x)", reason);
  enum ble_event_type ev = BLE_EVT_DISCONNECTED;
  if (k_msgq_put(&ble_event_q, &ev, K_NO_WAIT) != 0) {
    LOG_WRN("ble_event_q full; dropped DISCONNECTED");
  }
}

BT_CONN_CB_DEFINE(tb_conn_cb) = {
    .connected = connected,
    .disconnected = disconnected,
};

/* ------------------------------------------------------------------------- */
/* Init                                                                      */
/* ------------------------------------------------------------------------- */

int ble_service_init(void) {
  int err = bt_enable(NULL);
  if (err) {
    LOG_ERR("bt_enable failed: %d", err);
    return err;
  }

  /* Initial transition into ADVERTISING runs the entry action, which calls
   * bt_le_adv_start() once Bluetooth is up.
   */
  smf_set_initial(SMF_CTX(&my_ble_fsm), &ble_states[BLE_STATE_ADVERTISING]);
  LOG_INF("BLE Toothbrush service ready");
  return 0;
}
