#ifndef LED_ANIM_H
#define LED_ANIM_H

#include <stdint.h>

enum led_anim_mode {
  ANIM_OFF,
  ANIM_SOLID,
  ANIM_BREATHE_FAST,
  ANIM_BREATHE_SLOW,
  ANIM_BLINK_ALL
};

int led_anim_init(void);
void set_led_anim(enum led_anim_mode mode);
void led_anim_set_quadrant(uint8_t quadrant);

#endif // LED_ANIM_H
