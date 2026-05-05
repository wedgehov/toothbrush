#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/smf.h>

#include "app_fsm.h"
#include "ble_service.h"
#include "button_debounce.h"
#include "led_anim.h"

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

// The Queues
K_MSGQ_DEFINE(button_event_q, sizeof(struct button_event), 20, 4);
K_MSGQ_DEFINE(button_pressed_q, sizeof(enum button_id), 10, 4);
K_MSGQ_DEFINE(app_event_q, sizeof(enum app_event_type), 10, 4);
K_MSGQ_DEFINE(ble_event_q, sizeof(enum ble_event_type), 8, 4);

int main(void) {
  LOG_INF("Toothbrush Emulator Firmware Starting...");
  LOG_INF("Phase 2: Hardware + BLE peripheral");

  int err;

  err = led_anim_init();
  if (err != 0) {
    LOG_ERR("LED Animation init failed: %d", err);
    return err;
  }

  err = button_debounce_init();
  if (err != 0) {
    LOG_ERR("Button Debounce init failed: %d", err);
    return err;
  }

  err = ble_service_init();
  if (err != 0) {
    LOG_ERR("BLE service init failed: %d", err);
    return err;
  }

  app_fsm_init();

  struct k_poll_event poll_events[] = {
      K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                      K_POLL_MODE_NOTIFY_ONLY, &button_event_q,
                                      0),
      K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                      K_POLL_MODE_NOTIFY_ONLY,
                                      &button_pressed_q, 0),
      K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                      K_POLL_MODE_NOTIFY_ONLY, &app_event_q, 0),
      K_POLL_EVENT_STATIC_INITIALIZER(K_POLL_TYPE_MSGQ_DATA_AVAILABLE,
                                      K_POLL_MODE_NOTIFY_ONLY, &ble_event_q, 0),
  };

  while (1) {
    err = k_poll(poll_events, ARRAY_SIZE(poll_events), K_FOREVER);
    if (err != 0) {
      LOG_ERR("k_poll failed: %d", err);
      continue;
    }

    if (poll_events[0].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
      struct button_event btn_ev;
      while (k_msgq_get(&button_event_q, &btn_ev, K_NO_WAIT) == 0) {
        btn_ev.target_fsm->current_event = btn_ev.type;
        smf_run_state(SMF_CTX(btn_ev.target_fsm));
      }
      poll_events[0].state = K_POLL_STATE_NOT_READY;
    }

    if (poll_events[1].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
      enum button_id pressed_id;
      while (k_msgq_get(&button_pressed_q, &pressed_id, K_NO_WAIT) == 0) {
        enum app_event_type app_ev;

        switch (pressed_id) {
        case BTN_POWER:
          app_ev = APP_EVENT_POWER_PRESSED;
          break;
        case BTN_MODE:
          app_ev = APP_EVENT_MODE_PRESSED;
          break;
        case BTN_NEXT:
          app_ev = APP_EVENT_NEXT_PRESSED;
          break;
        case BTN_PREV:
          app_ev = APP_EVENT_PREV_PRESSED;
          break;
        default:
          continue;
        }

        err = k_msgq_put(&app_event_q, &app_ev, K_NO_WAIT);
        if (err != 0) {
          LOG_WRN("Dropped app event (queue full): %d", app_ev);
        }
      }
      poll_events[1].state = K_POLL_STATE_NOT_READY;
    }

    if (poll_events[2].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
      enum app_event_type app_ev;
      while (k_msgq_get(&app_event_q, &app_ev, K_NO_WAIT) == 0) {
        my_toothbrush.current_event = app_ev;
        smf_run_state(SMF_CTX(&my_toothbrush));
      }
      poll_events[2].state = K_POLL_STATE_NOT_READY;
    }

    if (poll_events[3].state == K_POLL_STATE_MSGQ_DATA_AVAILABLE) {
      enum ble_event_type ble_ev;
      while (k_msgq_get(&ble_event_q, &ble_ev, K_NO_WAIT) == 0) {
        my_ble_fsm.current_event = ble_ev;
        smf_run_state(SMF_CTX(&my_ble_fsm));
      }
      poll_events[3].state = K_POLL_STATE_NOT_READY;
    }
  }

  return 0;
}
