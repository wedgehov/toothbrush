#include "app_fsm.h"
#include "ble_service.h"
#include "led_anim.h"
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app_fsm, LOG_LEVEL_INF);

/* Total brushing session length, in seconds. */
#define BRUSHING_DURATION_SECONDS 120

enum app_state_index {
  APP_STATE_OFF,
  APP_STATE_ACTIVE,
  APP_STATE_CLEAN,
  APP_STATE_WHITE,
  APP_STATE_GUM_CARE,
  APP_STATE_DONE
};

static void app_timer_handler(struct k_timer *timer_id) {
  enum app_event_type ev = APP_EVENT_TIMER_EXPIRED;
  k_msgq_put(&app_event_q, &ev, K_NO_WAIT);
}

struct toothbrush_app my_toothbrush;
static const struct smf_state app_states[];

static void app_active_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  /* OFF (and app_fsm_init) already resets current_quadrant to 1, so a new
   * brushing session always starts at quadrant 1 here. We sync the LEDs and
   * start a 1 Hz periodic ticker; each tick increments elapsed_seconds and
   * republishes the State characteristic. When elapsed reaches
   * BRUSHING_DURATION_SECONDS, ACTIVE transitions to DONE. The child
   * state's entry publishes the initial (mode, quadrant, elapsed=0).
   */
  app->elapsed_seconds = 0;
  led_anim_set_quadrant(app->current_quadrant);
  LOG_INF("Toothbrush ACTIVE. Quadrant: %d", app->current_quadrant);
  k_timer_start(&app->state_timer, K_SECONDS(1), K_SECONDS(1));
}

static void app_active_exit(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  /* Stop the timer if we exit ACTIVE early (e.g. user turns it off) */
  k_timer_stop(&app->state_timer);
}

static enum smf_state_result app_active_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;

  if (app->current_event == APP_EVENT_POWER_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_OFF]);
    return SMF_EVENT_HANDLED;
  } else if (app->current_event == APP_EVENT_TIMER_EXPIRED) {
    /* 1 Hz tick: bump elapsed time, publish, and end the session if the
     * full duration has passed.
     */
    if (app->elapsed_seconds < UINT16_MAX) {
      app->elapsed_seconds++;
    }
    if (app->elapsed_seconds >= BRUSHING_DURATION_SECONDS) {
      smf_set_state(SMF_CTX(app), &app_states[APP_STATE_DONE]);
    } else {
      ble_publish_state(app->current_mode, app->current_quadrant,
                        app->elapsed_seconds);
    }
    return SMF_EVENT_HANDLED;
  } else if (app->current_event == APP_EVENT_NEXT_PRESSED) {
    app->current_quadrant = (app->current_quadrant % 4) + 1;
    LOG_INF("Quadrant changed to %d", app->current_quadrant);
    led_anim_set_quadrant(app->current_quadrant);
    ble_publish_state(app->current_mode, app->current_quadrant,
                      app->elapsed_seconds);
    return SMF_EVENT_HANDLED;
  } else if (app->current_event == APP_EVENT_PREV_PRESSED) {
    app->current_quadrant =
        (app->current_quadrant == 1) ? 4 : app->current_quadrant - 1;
    LOG_INF("Quadrant changed to %d", app->current_quadrant);
    led_anim_set_quadrant(app->current_quadrant);
    ble_publish_state(app->current_mode, app->current_quadrant,
                      app->elapsed_seconds);
    return SMF_EVENT_HANDLED;
  }

  /* Let child states handle MODE_PRESSED */
  return SMF_EVENT_PROPAGATE;
}

static void app_off_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  app->current_mode = TB_MODE_OFF;
  /* Reset quadrant so the next session starts at quadrant 1 and so the
   * advertised state always carries a valid 1..4 quadrant value, even when
   * the toothbrush is off. Elapsed time also resets to 0.
   */
  app->current_quadrant = 1;
  app->elapsed_seconds = 0;
  set_led_anim(ANIM_OFF);
  ble_publish_state(app->current_mode, app->current_quadrant,
                    app->elapsed_seconds);
}

static enum smf_state_result app_off_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  if (app->current_event == APP_EVENT_POWER_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_CLEAN]);
  }
  return SMF_EVENT_HANDLED;
}

static void app_clean_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  app->current_mode = TB_MODE_CLEAN;
  LOG_INF("Toothbrush is now in CLEAN MODE!");
  set_led_anim(ANIM_SOLID);
  ble_publish_state(app->current_mode, app->current_quadrant,
                    app->elapsed_seconds);
}

static enum smf_state_result app_clean_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;

  if (app->current_event == APP_EVENT_MODE_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_WHITE]);
    return SMF_EVENT_HANDLED;
  }
  return SMF_EVENT_PROPAGATE;
}

static void app_white_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  app->current_mode = TB_MODE_WHITE;
  LOG_INF("Toothbrush is now in WHITE MODE!");
  set_led_anim(ANIM_BREATHE_FAST);
  ble_publish_state(app->current_mode, app->current_quadrant,
                    app->elapsed_seconds);
}

static enum smf_state_result app_white_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  if (app->current_event == APP_EVENT_MODE_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_GUM_CARE]);
    return SMF_EVENT_HANDLED;
  }
  return SMF_EVENT_PROPAGATE;
}

static void app_gum_care_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  app->current_mode = TB_MODE_GUM_CARE;
  LOG_INF("Toothbrush is now in GUM CARE MODE!");
  set_led_anim(ANIM_BREATHE_SLOW);
  ble_publish_state(app->current_mode, app->current_quadrant,
                    app->elapsed_seconds);
}

static enum smf_state_result app_gum_care_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  if (app->current_event == APP_EVENT_MODE_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_CLEAN]);
    return SMF_EVENT_HANDLED;
  }
  return SMF_EVENT_PROPAGATE;
}

static void app_done_entry(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  app->current_mode = TB_MODE_DONE;
  /* Pin elapsed_seconds to the full duration so the phone sees a clean
   * "session complete" value while we blink. (active_exit already stopped
   * the periodic ticker, so elapsed will not advance further.)
   */
  app->elapsed_seconds = BRUSHING_DURATION_SECONDS;
  LOG_INF("Brushing complete! Blinking LEDs...");
  set_led_anim(ANIM_BLINK_ALL);
  ble_publish_state(app->current_mode, app->current_quadrant,
                    app->elapsed_seconds);
  /* Blink for 3 seconds before turning off (single-shot, replaces the
   * periodic ticker that active_exit just stopped).
   */
  k_timer_start(&app->state_timer, K_SECONDS(3), K_NO_WAIT);
}

static enum smf_state_result app_done_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;

  /* If 3 seconds passed, or user presses power, turn off */
  if (app->current_event == APP_EVENT_TIMER_EXPIRED ||
      app->current_event == APP_EVENT_POWER_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_OFF]);
    return SMF_EVENT_HANDLED;
  }

  /* Ignore all other buttons while blinking */
  return SMF_EVENT_HANDLED;
}

static const struct smf_state app_states[] = {
    [APP_STATE_OFF] =
        SMF_CREATE_STATE(app_off_entry, app_off_run, NULL, NULL, NULL),
    [APP_STATE_ACTIVE] = SMF_CREATE_STATE(app_active_entry, app_active_run,
                                          app_active_exit, NULL, NULL),
    [APP_STATE_CLEAN] = SMF_CREATE_STATE(app_clean_entry, app_clean_run, NULL,
                                         &app_states[APP_STATE_ACTIVE], NULL),
    [APP_STATE_WHITE] = SMF_CREATE_STATE(app_white_entry, app_white_run, NULL,
                                         &app_states[APP_STATE_ACTIVE], NULL),
    [APP_STATE_GUM_CARE] =
        SMF_CREATE_STATE(app_gum_care_entry, app_gum_care_run, NULL,
                         &app_states[APP_STATE_ACTIVE], NULL),
    [APP_STATE_DONE] =
        SMF_CREATE_STATE(app_done_entry, app_done_run, NULL, NULL, NULL),
};

void app_fsm_init(void) {
  k_timer_init(&my_toothbrush.state_timer, app_timer_handler, NULL);
  /* Ensure the very first publish carries a valid quadrant (1..4). */
  my_toothbrush.current_quadrant = 1;
  smf_set_initial(SMF_CTX(&my_toothbrush), &app_states[APP_STATE_OFF]);
}
