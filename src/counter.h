/* counter.h — 1 Hz counter module: init, reset, get. */

#ifndef COUNTER_H
#define COUNTER_H

#include <stdint.h>

/* Start the 1 Hz counter timer.  Call once from bt_ready_cb. */
int counter_init(void);

/* Reset the counter to zero.  Safe to call from any context. */
void counter_reset(void);

/* Return the current counter value.  Safe to call from any context. */
uint32_t counter_get(void);

#endif /* COUNTER_H */
