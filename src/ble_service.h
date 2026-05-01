/* ble_service.h — Custom GATT service: UUIDs, advertising data, public API. */

#ifndef BLE_SERVICE_H
#define BLE_SERVICE_H

#include <stdint.h>
#include <stddef.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/uuid.h>

/*
 * Custom BLE Peripheral Demo Service UUIDs (128-bit, company-defined).
 *
 * _VAL variants expand to the raw byte sequence accepted by BT_DATA_BYTES
 * and BT_UUID_128_ENCODE.  The non-_VAL macros produce a pointer to a
 * struct bt_uuid_128 for use in the GATT service definition.
 */
#define BLE_SVC_UUID_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde00)
#define BLE_CHAR_COUNTER_UUID_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde01)
#define BLE_CHAR_COMMAND_UUID_VAL \
	BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde02)

#define BLE_SVC_UUID          BT_UUID_DECLARE_128(BLE_SVC_UUID_VAL)
#define BLE_CHAR_COUNTER_UUID BT_UUID_DECLARE_128(BLE_CHAR_COUNTER_UUID_VAL)
#define BLE_CHAR_COMMAND_UUID BT_UUID_DECLARE_128(BLE_CHAR_COMMAND_UUID_VAL)

/* Advertising payload (flags + local name) */
extern const struct bt_data ble_ad[];
extern const size_t         ble_ad_len;

/* Scan response payload (128-bit service UUID — too long for adv payload) */
extern const struct bt_data ble_sd[];
extern const size_t         ble_sd_len;

/* Initialise BLE service and start advertising.  Call once from bt_ready_cb. */
int ble_service_init(void);

/* Send a GATT notification on the Counter characteristic.
 * Value is encoded little-endian before transmission.
 * Returns 0 on success, -ENOTCONN if no subscriber or no connection. */
int ble_service_notify_counter(uint32_t value);

/* Send a GATT notification on the Command characteristic (response path).
 * Returns 0 on success, -ENOTCONN if no subscriber or no connection. */
int ble_service_notify_response(const char *response, size_t len);

#endif /* BLE_SERVICE_H */
