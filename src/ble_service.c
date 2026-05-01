/* ble_service.c — GATT service definition, connection management, advertising.
 *
 * GATT attribute layout (indices used by bt_gatt_notify):
 *   [0] Primary Service declaration
 *   [1] Counter characteristic declaration
 *   [2] Counter characteristic value   <-- bt_gatt_notify target for counter
 *   [3] Counter CCCD
 *   [4] Command characteristic declaration
 *   [5] Command characteristic value   <-- bt_gatt_notify target for responses
 *   [6] Command CCCD
 *
 * Advertising restart: uses the 'recycled' connection callback, not
 * 'disconnected'.  In NCS v3.x the connection object is still live at
 * disconnected time; bt_le_adv_start from there races and returns -ENOMEM.
 * The recycled callback fires after the connection object is fully released.
 */

#include "ble_service.h"
#include "counter.h"
#include "cmd_handler.h"

#include <zephyr/kernel.h>
#include <errno.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/logging/log.h>

LOG_MODULE_REGISTER(ble_service, LOG_LEVEL_INF);

/* ── CCCD subscription state ─────────────────────────────────────────────── */

static bool counter_notify_enabled;
static bool cmd_notify_enabled;

/* ── Active connection ───────────────────────────────────────────────────── */

static struct bt_conn *current_conn;

/* ── GATT read/write/CCC callbacks (forward declarations) ────────────────── */

static ssize_t counter_read_cb(struct bt_conn *conn,
				const struct bt_gatt_attr *attr,
				void *buf, uint16_t len, uint16_t offset);

static ssize_t cmd_write_cb(struct bt_conn *conn,
			     const struct bt_gatt_attr *attr,
			     const void *buf, uint16_t len,
			     uint16_t offset, uint8_t flags);

static void counter_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value);
static void cmd_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value);

/* ── GATT service definition ─────────────────────────────────────────────── */

BT_GATT_SERVICE_DEFINE(periph_svc,
	/* [0] Primary service */
	BT_GATT_PRIMARY_SERVICE(BLE_SVC_UUID),

	/* [1] Counter characteristic declaration
	 * [2] Counter characteristic value — READ + NOTIFY, uint32 little-endian */
	BT_GATT_CHARACTERISTIC(BLE_CHAR_COUNTER_UUID,
			       BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_READ,
			       counter_read_cb, NULL, NULL),

	/* [3] Counter CCCD — client writes here to enable notifications */
	BT_GATT_CCC(counter_ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),

	/* [4] Command characteristic declaration
	 * [5] Command characteristic value — WRITE + NOTIFY (response path) */
	BT_GATT_CHARACTERISTIC(BLE_CHAR_COMMAND_UUID,
			       BT_GATT_CHRC_WRITE | BT_GATT_CHRC_NOTIFY,
			       BT_GATT_PERM_WRITE,
			       NULL, cmd_write_cb, NULL),

	/* [6] Command CCCD */
	BT_GATT_CCC(cmd_ccc_changed, BT_GATT_PERM_READ | BT_GATT_PERM_WRITE),
);

/* ── Advertising data ────────────────────────────────────────────────────── */

/* AD: flags + local name (short enough to fit in 31-byte adv payload) */
static const struct bt_data ad[] = {
	BT_DATA_BYTES(BT_DATA_FLAGS, BT_LE_AD_GENERAL | BT_LE_AD_NO_BREDR),
	BT_DATA(BT_DATA_NAME_COMPLETE,
		CONFIG_BT_DEVICE_NAME, sizeof(CONFIG_BT_DEVICE_NAME) - 1),
};

/* SD: full 128-bit service UUID — placed in scan response to keep adv short */
static const struct bt_data sd[] = {
	BT_DATA_BYTES(BT_DATA_UUID128_ALL, BLE_SVC_UUID_VAL),
};

const struct bt_data ble_ad[]  = {};   /* unused externally; ad[] used directly */
const size_t         ble_ad_len = 0;
const struct bt_data ble_sd[]  = {};
const size_t         ble_sd_len = 0;

/* ── Advertising parameter — 500 ms interval (Phase 3 power target) ─────── */

/* 800 * 0.625 ms = 500 ms.  Equal min/max removes jitter from interval
 * selection; the cost is marginally reduced coexistence flexibility. */
/* BT_LE_ADV_OPT_CONNECTABLE was renamed BT_LE_ADV_OPT_CONN in NCS v3.x */
static const struct bt_le_adv_param adv_param =
	BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONN,
			     800, /* min: 800 * 0.625 ms = 500 ms */
			     800, /* max: same */
			     NULL);

/* ── Advertising start (submitted via work queue from recycled callback) ──── */

static void adv_start_work_handler(struct k_work *work);
static K_WORK_DEFINE(adv_work, adv_start_work_handler);

static void adv_start_work_handler(struct k_work *work)
{
	int err = bt_le_adv_start(&adv_param, ad, ARRAY_SIZE(ad),
				  sd, ARRAY_SIZE(sd));
	if (err) {
		LOG_ERR("[BLE] Advertising start failed: %d", err);
	} else {
		LOG_INF("[BLE] Advertising started");
	}
}

/* ── Connection callbacks ────────────────────────────────────────────────── */

static void on_connected(struct bt_conn *conn, uint8_t err)
{
	if (err) {
		LOG_ERR("[BLE] Connection failed: %d", err);
		return;
	}

	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("[BLE] Connected: %s", addr);

	current_conn = bt_conn_ref(conn);

	/* MTU exchange is initiated by the central (nRF Connect requests MTU 247).
	 * The peripheral responds with its configured maximum (CONFIG_BT_L2CAP_TX_MTU=247).
	 * No peripheral-side initiation needed — bt_gatt_exchange_mtu requires
	 * CONFIG_BT_GATT_CLIENT=y which we intentionally omit. */

	/* Request 500 ms connection interval for low-power idle.
	 * The PPCP characteristic (CONFIG_BT_GAP_PERIPHERAL_PREF_PARAMS) is
	 * advisory; this L2CAP request actively negotiates the parameter.
	 * The central may refuse or clamp (iOS enforces its own floor). */
	int perr = bt_conn_le_param_update(conn, BT_LE_CONN_PARAM(400, 800, 0, 400));

	if (perr) {
		LOG_WRN("[BLE] Conn param update request failed: %d", perr);
	}
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason)
{
	char addr[BT_ADDR_LE_STR_LEN];

	bt_addr_le_to_str(bt_conn_get_dst(conn), addr, sizeof(addr));
	LOG_INF("[BLE] Disconnected: %s, reason 0x%02x", addr, reason);

	counter_notify_enabled = false;
	cmd_notify_enabled     = false;

	if (current_conn) {
		bt_conn_unref(current_conn);
		current_conn = NULL;
	}
}

static void on_recycled(void)
{
	/* Connection object fully released — safe to restart advertising */
	k_work_submit(&adv_work);
}

static void on_le_param_updated(struct bt_conn *conn, uint16_t interval,
				uint16_t latency, uint16_t timeout)
{
	/* interval units: 1.25 ms; timeout units: 10 ms */
	LOG_INF("[BLE] Conn params updated: interval %u ms, latency %u, timeout %u ms",
		(uint32_t)interval * 5 / 4, latency, (uint32_t)timeout * 10);
}

BT_CONN_CB_DEFINE(conn_cb) = {
	.connected        = on_connected,
	.disconnected     = on_disconnected,
	.recycled         = on_recycled,
	.le_param_updated = on_le_param_updated,
};

/* ── GATT callbacks ──────────────────────────────────────────────────────── */

static void counter_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	counter_notify_enabled = (value == BT_GATT_CCC_NOTIFY);
	LOG_INF("[BLE] Counter notifications %s",
		counter_notify_enabled ? "enabled" : "disabled");
}

static void cmd_ccc_changed(const struct bt_gatt_attr *attr, uint16_t value)
{
	cmd_notify_enabled = (value == BT_GATT_CCC_NOTIFY);
	LOG_INF("[BLE] Command notifications %s",
		cmd_notify_enabled ? "enabled" : "disabled");
}

static ssize_t counter_read_cb(struct bt_conn *conn,
				const struct bt_gatt_attr *attr,
				void *buf, uint16_t len, uint16_t offset)
{
	uint32_t val = sys_cpu_to_le32(counter_get());

	return bt_gatt_attr_read(conn, attr, buf, len, offset, &val, sizeof(val));
}

static ssize_t cmd_write_cb(struct bt_conn *conn,
			     const struct bt_gatt_attr *attr,
			     const void *buf, uint16_t len,
			     uint16_t offset, uint8_t flags)
{
	if (len < 1 || len > 20) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
	}
	if (offset != 0) {
		return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
	}

	char resp[32];
	int  resp_len = cmd_handler_process(buf, len, resp, sizeof(resp));

	if (resp_len > 0) {
		ble_service_notify_response(resp, (size_t)resp_len);
	}

	return len;
}

/* ── Public API ──────────────────────────────────────────────────────────── */

int ble_service_init(void)
{
	k_work_submit(&adv_work);
	return 0;
}

int ble_service_notify_counter(uint32_t value)
{
	if (!counter_notify_enabled || !current_conn) {
		return -ENOTCONN;
	}

	uint32_t le_val = sys_cpu_to_le32(value);

	return bt_gatt_notify(current_conn, &periph_svc.attrs[2],
			      &le_val, sizeof(le_val));
}

int ble_service_notify_response(const char *resp, size_t len)
{
	if (!cmd_notify_enabled || !current_conn) {
		return -ENOTCONN;
	}

	return bt_gatt_notify(current_conn, &periph_svc.attrs[5], resp, len);
}
