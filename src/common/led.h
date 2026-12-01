/* led.h — A board light on a GPIO pin, which may be wired to light when the pin is low. */
#ifndef LED_H
#define LED_H
#include <stdbool.h>
#include <stdint.h>

/* The value for the port's BSRR that lights (on) or darkens a light on `pin`. */
static inline uint32_t led_bsrr(uint16_t pin, bool on, bool active_low)
{
    return (on != active_low) ? (uint32_t)pin : (uint32_t)pin << 16;
}
#endif
