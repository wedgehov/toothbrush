#include "app_fsm.h"
#include "led_anim.h"
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(app_fsm, LOG_LEVEL_INF);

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
  /* Reset quadrant to 1 when turning on */
  app->current_quadrant = 1;
  led_anim_set_quadrant(app->current_quadrant);
  LOG_INF("Toothbrush ACTIVE. Quadrant: %d", app->current_quadrant);

  /* Start the 2-minute brushing timer */
  k_timer_start(&app->state_timer, K_MINUTES(2), K_NO_WAIT);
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
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_DONE]);
    return SMF_EVENT_HANDLED;
  } else if (app->current_event == APP_EVENT_NEXT_PRESSED) {
    app->current_quadrant = (app->current_quadrant % 4) + 1;
    LOG_INF("Quadrant changed to %d", app->current_quadrant);
    led_anim_set_quadrant(app->current_quadrant);
    return SMF_EVENT_HANDLED;
  } else if (app->current_event == APP_EVENT_PREV_PRESSED) {
    app->current_quadrant =
        (app->current_quadrant == 1) ? 4 : app->current_quadrant - 1;
    LOG_INF("Quadrant changed to %d", app->current_quadrant);
    led_anim_set_quadrant(app->current_quadrant);
    return SMF_EVENT_HANDLED;
  }

  /* Let child states handle MODE_PRESSED */
  return SMF_EVENT_PROPAGATE;
}

static void app_off_entry(void *o) { set_led_anim(ANIM_OFF); }

static enum smf_state_result app_off_run(void *o) {
  struct toothbrush_app *app = (struct toothbrush_app *)o;
  if (app->current_event == APP_EVENT_POWER_PRESSED) {
    smf_set_state(SMF_CTX(app), &app_states[APP_STATE_CLEAN]);
  }
  return SMF_EVENT_HANDLED;
}

static void app_clean_entry(void *o) {
  LOG_INF("Toothbrush is now in CLEAN MODE!");
  set_led_anim(ANIM_SOLID);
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
  LOG_INF("Toothbrush is now in WHITE MODE!");
  set_led_anim(ANIM_BREATHE_FAST);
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
  LOG_INF("Toothbrush is now in GUM CARE MODE!");
  set_led_anim(ANIM_BREATHE_SLOW);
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
  LOG_INF("Brushing complete! Blinking LEDs...");
  set_led_anim(ANIM_BLINK_ALL);
  /* Blink for 3 seconds before turning off */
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
  smf_set_initial(SMF_CTX(&my_toothbrush), &app_states[APP_STATE_OFF]);
}
