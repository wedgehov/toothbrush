#ifndef APP_FSM_H
#define APP_FSM_H

#include <zephyr/smf.h>

enum app_event_type {
  APP_EVENT_POWER_PRESSED,
  APP_EVENT_MODE_PRESSED,
  APP_EVENT_NEXT_PRESSED,
  APP_EVENT_PREV_PRESSED,
  APP_EVENT_TIMER_EXPIRED
};

extern struct k_msgq app_event_q;

struct toothbrush_app {
  struct smf_ctx ctx;
  enum app_event_type current_event;
  uint8_t current_quadrant;
  uint8_t current_mode; /* TB_MODE_* code (see ble_service.h) */
  uint16_t
      elapsed_seconds; /* Seconds elapsed in the current brushing session */
  struct k_timer state_timer;
};

extern struct toothbrush_app my_toothbrush;

void app_fsm_init(void);

#endif // APP_FSM_H
