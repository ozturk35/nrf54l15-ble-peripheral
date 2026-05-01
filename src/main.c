/* main.c — Application entry point.  Initialises BLE and starts the service. */

#include "ble_service.h"
#include "counter.h"
#include "cmd_handler.h"

#include <zephyr/kernel.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(main, LOG_LEVEL_INF);

static void bt_ready_cb(int err)
{
	if (err) {
		LOG_ERR("Bluetooth init failed: %d", err);
		return;
	}

	LOG_INF("nRF54L15 BLE Peripheral — Bluetooth ready");

	counter_init();
	cmd_handler_init();
	ble_service_init();
}

int main(void)
{
	int err;

	LOG_INF("nRF54L15 BLE Peripheral starting");

	err = bt_enable(bt_ready_cb);
	if (err) {
		LOG_ERR("bt_enable failed: %d", err);
		return err;
	}

	return 0;
}
