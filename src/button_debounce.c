#include "button_debounce.h"
#include <zephyr/logging/log.h>
#include <zephyr/sys/atomic.h>

LOG_MODULE_REGISTER(button_debounce, LOG_LEVEL_INF);

/* Count of events dropped from ISR context. We do not log inside the ISR
 * because CONFIG_LOG_MODE_IMMEDIATE makes log calls block on the UART/RTT
 * backend, which can cascade into the very overflow we are reporting.
 */
static atomic_t dropped_events_count;

enum state_index {
  STATE_IDLE,
  STATE_DEBOUNCING_PRESS,
  STATE_PRESSED,
  STATE_DEBOUNCING_RELEASE
};

static const struct smf_state debounce_states[];

static enum smf_state_result idle_run(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  if (fsm->current_event == EVENT_HIGH_EDGE) {
    LOG_INF("%s Pressed! (Zero Latency Action)", fsm->name);
    enum button_id pressed_id = fsm->id;
    int err = k_msgq_put(&button_pressed_q, &pressed_id, K_NO_WAIT);
    if (err != 0) {
      LOG_WRN("Dropped pressed event for %s (queue full)", fsm->name);
    }
    smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_DEBOUNCING_PRESS]);
  }
  return SMF_EVENT_HANDLED;
}

static void debounce_press_entry(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  k_timer_start(&fsm->timer, K_MSEC(50), K_NO_WAIT);
}

static enum smf_state_result debounce_press_run(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  if (fsm->current_event == EVENT_TIMEOUT) {
    int val = gpio_pin_get_dt(&fsm->pin);
    if (val < 0) {
      LOG_ERR("Failed to read %s state", fsm->name);
    } else if (val == 1) {
      smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_PRESSED]);
    } else {
      smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_IDLE]);
    }
  } else {
    /* Any non-timeout event is an edge; restart settle window. */
    k_timer_start(&fsm->timer, K_MSEC(50), K_NO_WAIT);
  }
  return SMF_EVENT_HANDLED;
}

static enum smf_state_result pressed_run(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  if (fsm->current_event == EVENT_LOW_EDGE) {
    LOG_INF("%s Released!", fsm->name);
    smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_DEBOUNCING_RELEASE]);
  }
  return SMF_EVENT_HANDLED;
}

static void debounce_release_entry(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  k_timer_start(&fsm->timer, K_MSEC(50), K_NO_WAIT);
}

static enum smf_state_result debounce_release_run(void *o) {
  struct debounce_fsm *fsm = (struct debounce_fsm *)o;
  if (fsm->current_event == EVENT_TIMEOUT) {
    int val = gpio_pin_get_dt(&fsm->pin);
    if (val < 0) {
      LOG_ERR("Failed to read %s state", fsm->name);
    } else if (val == 0) {
      smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_IDLE]);
    } else {
      smf_set_state(SMF_CTX(fsm), &debounce_states[STATE_PRESSED]);
    }
  } else {
    /* Any non-timeout event is an edge; restart settle window. */
    k_timer_start(&fsm->timer, K_MSEC(50), K_NO_WAIT);
  }
  return SMF_EVENT_HANDLED;
}

static const struct smf_state debounce_states[] = {
    [STATE_IDLE] = SMF_CREATE_STATE(NULL, idle_run, NULL, NULL, NULL),
    [STATE_DEBOUNCING_PRESS] = SMF_CREATE_STATE(
        debounce_press_entry, debounce_press_run, NULL, NULL, NULL),
    [STATE_PRESSED] = SMF_CREATE_STATE(NULL, pressed_run, NULL, NULL, NULL),
    [STATE_DEBOUNCING_RELEASE] = SMF_CREATE_STATE(
        debounce_release_entry, debounce_release_run, NULL, NULL, NULL),
};

static struct debounce_fsm my_buttons[] = {
    {.pin = GPIO_DT_SPEC_GET(DT_ALIAS(sw_power), gpios),
     .name = "Power Button",
     .id = BTN_POWER},
    {.pin = GPIO_DT_SPEC_GET(DT_ALIAS(sw_mode), gpios),
     .name = "Mode Button",
     .id = BTN_MODE},
    {.pin = GPIO_DT_SPEC_GET(DT_ALIAS(sw_quad_next), gpios),
     .name = "Next Button",
     .id = BTN_NEXT},
    {.pin = GPIO_DT_SPEC_GET(DT_ALIAS(sw_quad_prev), gpios),
     .name = "Prev Button",
     .id = BTN_PREV}};

static void enqueue_button_event(struct debounce_fsm *fsm,
                                 enum button_event_type type) {
  struct button_event ev = {.target_fsm = fsm, .type = type};
  int err = k_msgq_put(&button_event_q, &ev, K_NO_WAIT);
  if (err != 0) {
    /* ISR-safe: bump a counter instead of logging. Inspect via debugger or
     * button_debounce_get_dropped_events() from a thread context.
     */
    atomic_inc(&dropped_events_count);
  }
}

int button_debounce_get_dropped_events(void) {
  return (int)atomic_get(&dropped_events_count);
}

static void timer_isr_callback(struct k_timer *timer_id) {
  struct debounce_fsm *fsm = CONTAINER_OF(timer_id, struct debounce_fsm, timer);
  enqueue_button_event(fsm, EVENT_TIMEOUT);
}

static void button_isr_callback(const struct device *port,
                                struct gpio_callback *cb, uint32_t pins) {
  ARG_UNUSED(port);
  ARG_UNUSED(pins);

  struct debounce_fsm *fsm = CONTAINER_OF(cb, struct debounce_fsm, cb_data);
  int val = gpio_pin_get_dt(&fsm->pin);

  if (val == 1) {
    enqueue_button_event(fsm, EVENT_HIGH_EDGE);
  } else {
    enqueue_button_event(fsm, EVENT_LOW_EDGE);
  }
}

int button_debounce_init(void) {
  for (int i = 0; i < ARRAY_SIZE(my_buttons); i++) {
    struct debounce_fsm *fsm = &my_buttons[i];

    if (!gpio_is_ready_dt(&fsm->pin)) {
      LOG_ERR("Error: %s hardware is not ready!", fsm->name);
      return -ENODEV;
    }

    int err = gpio_pin_configure_dt(&fsm->pin, GPIO_INPUT);
    if (err != 0) {
      LOG_ERR("Failed to configure %s", fsm->name);
      return err;
    }

    gpio_init_callback(&fsm->cb_data, button_isr_callback, BIT(fsm->pin.pin));
    err = gpio_add_callback(fsm->pin.port, &fsm->cb_data);
    if (err != 0) {
      LOG_ERR("Failed to add callback for %s", fsm->name);
      return err;
    }

    err = gpio_pin_interrupt_configure_dt(&fsm->pin, GPIO_INT_EDGE_BOTH);
    if (err != 0) {
      LOG_ERR("Failed to configure interrupt for %s", fsm->name);
      return err;
    }

    k_timer_init(&fsm->timer, timer_isr_callback, NULL);
    smf_set_initial(SMF_CTX(fsm), &debounce_states[STATE_IDLE]);
  }
  return 0;
}
