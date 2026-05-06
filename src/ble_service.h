#ifndef BLE_SERVICE_H
#define BLE_SERVICE_H

#include <stdint.h>
#include <zephyr/kernel.h>
#include <zephyr/smf.h>

/* Toothbrush mode codes used as the first byte of the State characteristic. */
#define TB_MODE_OFF 0
#define TB_MODE_CLEAN 1
#define TB_MODE_WHITE 2
#define TB_MODE_GUM_CARE 3
#define TB_MODE_DONE 4

/* Events consumed by the BLE FSM. Produced by the Zephyr connection
 * callbacks and routed through ble_event_q.
 */
enum ble_event_type {
  BLE_EVT_CONNECTED,
  BLE_EVT_DISCONNECTED,
};

struct ble_fsm {
  struct smf_ctx ctx;
  enum ble_event_type current_event;
};

extern struct k_msgq ble_event_q;
extern struct ble_fsm my_ble_fsm;

/* Initialize the Bluetooth subsystem and the BLE FSM. The FSM's initial
 * state is ADVERTISING, so this also starts advertising. Must be called
 * once after all other modules are initialized.
 */
int ble_service_init(void);

/* Update the advertised state and notify any subscribed central. Safe to
 * call from any thread context; this is the toothbrush's outbound channel.
 *
 * Wire format of the State characteristic (4 bytes, little-endian):
 *   byte 0:   mode (TB_MODE_*)
 *   byte 1:   quadrant (1..4)
 *   bytes 2-3: elapsed_seconds (uint16, little-endian)
 */
void ble_publish_state(uint8_t mode, uint8_t quadrant,
                       uint16_t elapsed_seconds);

/* Return the currently configured brushing-session length, in seconds.
 * Backed by the BLE Duration characteristic; defaults to 120 s and is
 * clamped on write to a sensible range (see ble_service.c).
 */
uint16_t ble_get_brushing_duration(void);

#endif // BLE_SERVICE_H
