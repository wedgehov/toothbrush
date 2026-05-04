#ifndef BUTTON_DEBOUNCE_H
#define BUTTON_DEBOUNCE_H

#include <zephyr/drivers/gpio.h>
#include <zephyr/kernel.h>
#include <zephyr/smf.h>

enum button_id { BTN_POWER, BTN_MODE, BTN_NEXT, BTN_PREV };

enum button_event_type { EVENT_HIGH_EDGE, EVENT_LOW_EDGE, EVENT_TIMEOUT };

struct debounce_fsm {
  struct smf_ctx ctx;
  struct k_timer timer;
  struct gpio_callback cb_data;
  enum button_event_type current_event;
  const struct gpio_dt_spec pin;
  const char *name;
  enum button_id id;
};

struct button_event {
  struct debounce_fsm *target_fsm;
  enum button_event_type type;
};

extern struct k_msgq button_event_q;
extern struct k_msgq button_pressed_q;

int button_debounce_init(void);

/* Number of raw button events dropped due to button_event_q being full.
 * Safe to call from any thread context.
 */
int button_debounce_get_dropped_events(void);

#endif // BUTTON_DEBOUNCE_H
