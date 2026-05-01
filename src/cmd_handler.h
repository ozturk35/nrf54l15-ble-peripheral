/* cmd_handler.h — Text command processor: receives write payload, returns response. */

#ifndef CMD_HANDLER_H
#define CMD_HANDLER_H

#include <stdint.h>
#include <stddef.h>

/* Initialise the command handler.  Call once from bt_ready_cb. */
int cmd_handler_init(void);

/* Process a raw write payload (NOT null-terminated, 1–20 bytes).
 * Formats a response string into resp_buf.
 * Returns the number of bytes written, or negative on error. */
int cmd_handler_process(const uint8_t *buf, uint16_t len,
			char *resp_buf, size_t resp_max);

#endif /* CMD_HANDLER_H */
