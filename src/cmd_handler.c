/* cmd_handler.c — Text command processor.
 *
 * Receives a raw (non-null-terminated) write payload from the BLE GATT layer,
 * formats a response string, and returns its length.  The caller is responsible
 * for sending the response notification.
 *
 * Supported commands:
 *   <any text 1–20 bytes>  →  "CMD:<text> OK"
 *   reset                  →  "CMD:reset COUNTER_RESET"  (resets counter to 0)
 */

#include "cmd_handler.h"
#include "counter.h"

#include <string.h>
#include <stdio.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(cmd_handler, LOG_LEVEL_INF);

int cmd_handler_init(void)
{
	return 0;
}

int cmd_handler_process(const uint8_t *buf, uint16_t len,
			char *resp_buf, size_t resp_max)
{
	if (!buf || len < 1 || len > 20 || !resp_buf || resp_max < 1) {
		return -1;
	}

	/* Copy to null-terminated buffer for string ops */
	char cmd[21];

	memcpy(cmd, buf, len);
	cmd[len] = '\0';

	int resp_len;

	if (len == 5 && memcmp(cmd, "reset", 5) == 0) {
		counter_reset();
		resp_len = snprintf(resp_buf, resp_max, "CMD:reset COUNTER_RESET");
	} else {
		resp_len = snprintf(resp_buf, resp_max, "CMD:%.*s OK", (int)len, cmd);
	}

	LOG_INF("CMD rx: \"%s\" → \"%s\"", cmd, resp_buf);

	return resp_len;
}
