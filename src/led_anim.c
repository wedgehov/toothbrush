#include "led_anim.h"
#include <zephyr/drivers/pwm.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(led_anim, LOG_LEVEL_INF);

static const struct pwm_dt_spec pwm_leds[4] = {
    PWM_DT_SPEC_GET(DT_ALIAS(pwm_led1)), PWM_DT_SPEC_GET(DT_ALIAS(pwm_led2)),
    PWM_DT_SPEC_GET(DT_ALIAS(pwm_led3)), PWM_DT_SPEC_GET(DT_ALIAS(pwm_led4))};

/* Animation tick rate (50 Hz) for breathing modes. */
#define LED_ANIM_TICK K_MSEC(20)
/* Per-tick brightness step for fast / slow breathing (0..100 scale). */
#define FADE_STEP_FAST 5
#define FADE_STEP_SLOW 2

/* State shared between the writer thread (set_led_anim,
 * led_anim_set_quadrant) and the reader (led_anim_handler running on the
 * system workqueue). All access must go through anim_lock to avoid torn
 * reads of related fields (e.g. mode + fade_step).
 */
static struct k_spinlock anim_lock;
static enum led_anim_mode current_anim = ANIM_OFF;
static int brightness = 0;
static int fade_step = 0;
static uint8_t active_quadrant = 1;
static int tick_counter = 0;

static struct k_work_delayable led_anim_work;

static void led_anim_handler(struct k_work *work) {
  ARG_UNUSED(work);

  enum led_anim_mode anim;
  uint8_t quadrant;
  uint64_t active_pulse;

  k_spinlock_key_t key = k_spin_lock(&anim_lock);
  anim = current_anim;
  quadrant = active_quadrant;

  if (anim == ANIM_OFF) {
    active_pulse = 0;
  } else if (anim == ANIM_SOLID) {
    active_pulse = pwm_leds[0].period;
  } else if (anim == ANIM_BLINK_ALL) {
    tick_counter++;
    if (tick_counter >= 5) { /* 5 ticks * 20ms = 100ms */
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
  k_spin_unlock(&anim_lock, key);

  for (int i = 0; i < 4; i++) {
    /* active_quadrant is 1-indexed (1, 2, 3, 4) */
    if (anim == ANIM_BLINK_ALL) {
      pwm_set_pulse_dt(&pwm_leds[i], (uint32_t)active_pulse);
    } else if (anim != ANIM_OFF && (i + 1) == quadrant) {
      pwm_set_pulse_dt(&pwm_leds[i], (uint32_t)active_pulse);
    } else {
      pwm_set_pulse_dt(&pwm_leds[i], 0);
    }
  }

  if (anim != ANIM_OFF && anim != ANIM_SOLID) {
    k_work_reschedule(&led_anim_work, LED_ANIM_TICK);
  }
}

void set_led_anim(enum led_anim_mode mode) {
  k_spinlock_key_t key = k_spin_lock(&anim_lock);
  current_anim = mode;
  if (mode == ANIM_BREATHE_FAST) {
    fade_step = FADE_STEP_FAST;
  } else if (mode == ANIM_BREATHE_SLOW) {
    fade_step = FADE_STEP_SLOW;
  } else if (mode == ANIM_BLINK_ALL) {
    brightness = 100;
    tick_counter = 0;
  }
  k_spin_unlock(&anim_lock, key);

  k_work_reschedule(&led_anim_work, K_NO_WAIT);
}

void led_anim_set_quadrant(uint8_t quadrant) {
  k_spinlock_key_t key = k_spin_lock(&anim_lock);
  active_quadrant = quadrant;
  k_spin_unlock(&anim_lock, key);

  k_work_reschedule(&led_anim_work, K_NO_WAIT);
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
