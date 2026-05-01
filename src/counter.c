/* counter.c — 1 Hz counter with GATT notification on the system work queue.
 *
 * The k_timer expiry runs in ISR context — bt_gatt_notify must NOT be called
 * there.  Pattern: timer expiry increments the atomic and submits a k_work
 * item; the work handler runs in the system workqueue thread and calls notify.
 */

#include "counter.h"
#include "ble_service.h"

#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(counter, LOG_LEVEL_INF);

static atomic_t counter_val = ATOMIC_INIT(0);

static void counter_work_handler(struct k_work *work);
static K_WORK_DEFINE(counter_work, counter_work_handler);

static struct k_timer counter_timer;

static void counter_timer_expiry(struct k_timer *timer)
{
	/* ISR context — only atomic ops and work submission allowed here */
	atomic_inc(&counter_val);
	k_work_submit(&counter_work);
}

static void counter_work_handler(struct k_work *work)
{
	uint32_t val = (uint32_t)atomic_get(&counter_val);
	int err = ble_service_notify_counter(val);

	if (err && err != -ENOTCONN) {
		LOG_WRN("Counter notify failed: %d", err);
	}
}

int counter_init(void)
{
	k_timer_init(&counter_timer, counter_timer_expiry, NULL);
	k_timer_start(&counter_timer, K_SECONDS(1), K_SECONDS(1));
	LOG_INF("Counter started");
	return 0;
}

void counter_reset(void)
{
	atomic_set(&counter_val, 0);
	LOG_INF("Counter reset to 0");
}

uint32_t counter_get(void)
{
	return (uint32_t)atomic_get(&counter_val);
}
