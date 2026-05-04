#include "led_anim.h"
#include <zephyr/drivers/pwm.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(led_anim, LOG_LEVEL_INF);

static const struct pwm_dt_spec pwm_leds[4] = {
    PWM_DT_SPEC_GET(DT_ALIAS(pwm_led1)), PWM_DT_SPEC_GET(DT_ALIAS(pwm_led2)),
    PWM_DT_SPEC_GET(DT_ALIAS(pwm_led3)), PWM_DT_SPEC_GET(DT_ALIAS(pwm_led4))};

/* Animation tick rate (50 Hz) for breathing and blink modes. */
#define LED_ANIM_TICK K_MSEC(20)
/* Per-tick brightness step for fast / slow breathing (0..100 scale). */
#define FADE_STEP_FAST 5
#define FADE_STEP_SLOW 2
/* Number of 20 ms ticks between blink toggles (=> 5 Hz blink). */
#define BLINK_TOGGLE_TICKS 5

/* Internal command queue: how every other module talks to this module.
 * Pushing a command + waking the worker is the ONLY way to mutate animation
 * state. The handler owns the state exclusively, so no locking is required.
 */
enum led_cmd_type { LED_CMD_SET_ANIM, LED_CMD_SET_QUADRANT };

struct led_cmd {
  enum led_cmd_type type;
  union {
    enum led_anim_mode anim;
    uint8_t quadrant;
  } payload;
};

K_MSGQ_DEFINE(led_cmd_q, sizeof(struct led_cmd), 8, 4);

/* All variables below are private to the system workqueue context.
 * The public set_*() functions never touch them directly; they only push
 * commands into led_cmd_q and wake the handler.
 */
static enum led_anim_mode current_anim = ANIM_OFF;
static int brightness = 0;
static int fade_step = 0;
static uint8_t active_quadrant = 1;
static int tick_counter = 0;

static struct k_work_delayable led_anim_work;

static void apply_cmd(const struct led_cmd *cmd) {
  switch (cmd->type) {
  case LED_CMD_SET_ANIM:
    current_anim = cmd->payload.anim;
    if (current_anim == ANIM_BREATHE_FAST) {
      fade_step = FADE_STEP_FAST;
    } else if (current_anim == ANIM_BREATHE_SLOW) {
      fade_step = FADE_STEP_SLOW;
    } else if (current_anim == ANIM_BLINK_ALL) {
      brightness = 100;
      tick_counter = 0;
    }
    break;
  case LED_CMD_SET_QUADRANT:
    active_quadrant = cmd->payload.quadrant;
    break;
  }
}

static void led_anim_handler(struct k_work *work) {
  ARG_UNUSED(work);

  /* 1. Drain any commands enqueued since the last tick. */
  struct led_cmd cmd;
  while (k_msgq_get(&led_cmd_q, &cmd, K_NO_WAIT) == 0) {
    apply_cmd(&cmd);
  }

  /* 2. Compute this frame's pulse width based on the current mode. */
  uint64_t active_pulse;
  if (current_anim == ANIM_OFF) {
    active_pulse = 0;
  } else if (current_anim == ANIM_SOLID) {
    active_pulse = pwm_leds[0].period;
  } else if (current_anim == ANIM_BLINK_ALL) {
    tick_counter++;
    if (tick_counter >= BLINK_TOGGLE_TICKS) {
      tick_counter = 0;
      brightness = (brightness == 0) ? 100 : 0;
    }
    active_pulse = ((uint64_t)pwm_leds[0].period * brightness) / 100;
  } else {
    brightness += fade_step;
    if (brightness >= 100) {
      brightness = 100;
      fade_step = -fade_step;
    } else if (brightness <= 0) {
      brightness = 0;
      fade_step = -fade_step;
    }
    active_pulse = ((uint64_t)pwm_leds[0].period * brightness) / 100;
  }

  /* 3. Push to hardware. */
  for (int i = 0; i < 4; i++) {
    /* active_quadrant is 1-indexed (1, 2, 3, 4) */
    if (current_anim == ANIM_BLINK_ALL) {
      pwm_set_pulse_dt(&pwm_leds[i], (uint32_t)active_pulse);
    } else if (current_anim != ANIM_OFF && (i + 1) == active_quadrant) {
      pwm_set_pulse_dt(&pwm_leds[i], (uint32_t)active_pulse);
    } else {
      pwm_set_pulse_dt(&pwm_leds[i], 0);
    }
  }

  /* 4. Reschedule for the next frame, but only for animated modes. */
  if (current_anim != ANIM_OFF && current_anim != ANIM_SOLID) {
    k_work_reschedule(&led_anim_work, LED_ANIM_TICK);
  }
}

static void post_cmd(const struct led_cmd *cmd) {
  if (k_msgq_put(&led_cmd_q, cmd, K_NO_WAIT) != 0) {
    LOG_WRN("led_cmd_q full; command dropped (type=%d)", cmd->type);
    return;
  }
  /* Wake the handler so it picks up the command immediately. */
  k_work_reschedule(&led_anim_work, K_NO_WAIT);
}

void set_led_anim(enum led_anim_mode mode) {
  struct led_cmd cmd = {.type = LED_CMD_SET_ANIM, .payload.anim = mode};
  post_cmd(&cmd);
}

void led_anim_set_quadrant(uint8_t quadrant) {
  struct led_cmd cmd = {.type = LED_CMD_SET_QUADRANT,
                        .payload.quadrant = quadrant};
  post_cmd(&cmd);
}

int led_anim_init(void) {
  for (int i = 0; i < ARRAY_SIZE(pwm_leds); i++) {
    if (!pwm_is_ready_dt(&pwm_leds[i])) {
      LOG_ERR("Error: PWM LED %d hardware is not ready!", i + 1);
      return -ENODEV;
    }
  }

  k_work_init_delayable(&led_anim_work, led_anim_handler);
  return 0;
}
