# nRF54L15 BLE Peripheral — Implementation Plan

## Environment Summary (critical before you start)

| Item | Value |
|---|---|
| NCS version | v3.2.4, managed by nrfutil toolchain-manager |
| All build/flash commands | Must be wrapped: `$NRFUTIL toolchain-manager launch --ncs-version v3.2.4 -- west <cmd>` |
| `$NRFUTIL` | `/home/ozturk/dev/sdks/nrf/bin/nrfutil` |
| NCS root | `/home/ozturk/dev/sdks/nrf/ncs` |
| Project root | `~/dev/firmware/nrf54l15_ble_peripheral/` |
| Build target | `nrf54l15dk/nrf54l15/cpuapp` |
| Serial (UART) | RFC2217 `localhost:4003` / symlink `/dev/bench_nrf51` |
| Flash | `west flash` (board.cmake auto-selects J-Link `nRF54L15_M33 @ 4000 kHz`) |
| GitHub remote | `git@github.com:ozturk35/nrf54l15-ble-peripheral.git` |

---

## Architectural Decisions & Gotchas (read before coding)

### 1. cpuapp is the only application core — no cpurad split

Unlike nRF5340, the nRF54L15 is a single-core BLE device. The BLE radio controller (`BT_LL_SOFTDEVICE`, i.e. Nordic SoftDevice Controller) runs inside the same `cpuapp` binary via the MPSL (Multiprotocol Service Layer). There is no separate network-core image, no `sysbuild`, no IPC. A plain single-image `west build` is all that is required. Do not add a `sysbuild/` directory.

### 2. BT_LL_SOFTDEVICE is auto-selected — no explicit Kconfig needed

On `SOC_SERIES_NRF54LX`, `CONFIG_BT_LL_SOFTDEVICE=y` is the Kconfig default. It depends on `DT_HAS_NORDIC_BT_HCI_SDC_ENABLED`, which is satisfied by the board DTS. You just need `CONFIG_BT=y` and `CONFIG_BT_PERIPHERAL=y` and the controller wires up automatically.

### 3. BT RX stack size for nRF54LX (no SMP)

The NCS Kconfig default for `BT_RX_STACK_SIZE` on `SOC_SERIES_NRF54LX` without SMP is `2048`. Since this project has no pairing/SMP, you do not need to override `BT_RX_STACK_SIZE` explicitly. Add `CONFIG_BT_RX_STACK_SIZE=2560` to `boards/nrf54l15dk_nrf54l15_cpuapp.conf` as insurance.

### 4. Correct PPCP Kconfig symbol names

The FSD lists `CONFIG_BT_GAP_PERIPHERAL_PREF_MIN_INT` — this is WRONG. The actual Zephyr symbol names (confirmed in `Kconfig.gatt`) are:

```kconfig
CONFIG_BT_GAP_PERIPHERAL_PREF_PARAMS=y        # enables the PPCP GAP characteristic
CONFIG_BT_PERIPHERAL_PREF_MIN_INT=400          # 400 * 1.25 ms = 500 ms
CONFIG_BT_PERIPHERAL_PREF_MAX_INT=800          # 1000 ms
CONFIG_BT_PERIPHERAL_PREF_LATENCY=0
CONFIG_BT_PERIPHERAL_PREF_TIMEOUT=400          # 4 s (in 10 ms units)
```

These control the PPCP characteristic in GAP. For an active L2CAP parameter update on connection, additionally call `bt_conn_le_param_update()` from the `connected` callback using `BT_LE_CONN_PARAM(400, 800, 0, 400)`.

### 5. MTU and command response length

Default ATT MTU is 23 bytes; the notification payload is 20 bytes (23 minus opcode + handle). The command response format `CMD:<20 chars> OK` = 27 bytes, which overflows. Resolution:

- In the `connected` callback, call `bt_gatt_exchange_mtu()` with a callback.
- Set `CONFIG_BT_L2CAP_TX_MTU=247` and `CONFIG_BT_BUF_ACL_RX_SIZE=251` to support up to 244-byte ATT payloads.
- The response fits in 27 bytes at any negotiated MTU ≥ 30. nRF Connect mobile supports MTU 247, so it works in practice.
- Document in code: if MTU stays at 23, truncate command to 12 chars so response is `CMD:` + 12 + ` OK` = 19 bytes.

### 6. GATT notify from timer callback — must use work queue

`k_timer` callbacks run in ISR (interrupt) context. `bt_gatt_notify` must not be called from ISR. The pattern is: timer callback calls `k_work_submit(&counter_work)`, and the work handler (running in the system workqueue thread context) calls `bt_gatt_notify`. This is the canonical Zephyr pattern.

### 7. CCCD subscription tracking

Use the `BT_GATT_CCC` descriptor with a `ccc_cfg_changed` callback that sets a module-level `bool counter_notify_enabled` flag. Check this flag in the work handler before calling `bt_gatt_notify`. Use `bt_gatt_is_subscribed()` in the work handler as the authoritative check (handles race conditions at disconnect).

### 8. Advertising restart — use `recycled` callback

In NCS v3.x / Zephyr v4.x, the correct pattern for restarting advertising after disconnect is NOT to restart from `disconnected`. You must wait for the `recycled` callback in `BT_CONN_CB_DEFINE`, which fires when the connection object is fully released. Submit advertising to the work queue from there. This is the pattern used in `peripheral_lbs`, `peripheral_uart`.

### 9. Power management on nRF54L15

`CONFIG_PM=y` enables Zephyr system power management (CPU idle states). `CONFIG_PM_DEVICE=y` enables device-level PM (lets peripherals like UART be suspended). The nRF54L15 SoC exposes CPU sleep through MPSL, which coordinates with the BLE radio. For Phase 3, disable UART during power measurement or reduce log verbosity — the UART clock prevents deep sleep.

### 10. GATT attribute index for `bt_gatt_notify`

With `BT_GATT_SERVICE_DEFINE`, attributes are indexed starting from 0 (service declaration). For a service with structure:
```
[0] Primary Service
[1] Counter Characteristic Declaration
[2] Counter Characteristic Value     ← pass &svc.attrs[2] to bt_gatt_notify
[3] Counter CCC
[4] Command Characteristic Declaration
[5] Command Characteristic Value     ← pass &svc.attrs[5] to bt_gatt_notify
[6] Command CCC
```

### 11. ATT error for write > 20 bytes

In the write callback, check `len > 20` and return `BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN)`. Also check `len == 0` and return same error for the empty write edge case (TC-EC-03).

---

## Phase 1 — Infrastructure Foundation

**Goal:** Clean build, BLE advertising visible in nRF Connect, GATT skeleton registered.

### Files to Create

```
nrf54l15_ble_peripheral/
├── CMakeLists.txt
├── prj.conf
├── boards/
│   └── nrf54l15dk_nrf54l15_cpuapp.conf
├── src/
│   ├── main.c
│   ├── ble_service.h
│   ├── ble_service.c
│   ├── counter.c      (stub)
│   └── cmd_handler.c  (stub)
```

### Step 1.1 — `CMakeLists.txt`

```cmake
cmake_minimum_required(VERSION 3.20.0)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(nrf54l15_ble_peripheral VERSION 0.1.0)

target_sources(app PRIVATE
    src/main.c
    src/ble_service.c
    src/counter.c
    src/cmd_handler.c
)

target_include_directories(app PRIVATE src)
```

### Step 1.2 — `prj.conf` (Phase 1 values)

```kconfig
# ===== BLE =====
CONFIG_BT=y
CONFIG_BT_PERIPHERAL=y
CONFIG_BT_DEVICE_NAME="nRF54L15-Periph"
CONFIG_BT_DEVICE_APPEARANCE=0
CONFIG_BT_MAX_CONN=1
CONFIG_BT_GATT_CLIENT=n

# ===== MTU =====
CONFIG_BT_L2CAP_TX_MTU=247
CONFIG_BT_BUF_ACL_RX_SIZE=251

# ===== Logging =====
CONFIG_LOG=y
CONFIG_LOG_DEFAULT_LEVEL=3

# ===== UART console =====
CONFIG_SERIAL=y
CONFIG_UART_CONSOLE=y
CONFIG_CONSOLE=y

# ===== Workqueue stack =====
CONFIG_SYSTEM_WORKQUEUE_STACK_SIZE=2048
```

### Step 1.3 — `boards/nrf54l15dk_nrf54l15_cpuapp.conf`

```kconfig
CONFIG_BT_RX_STACK_SIZE=2560
```

### Step 1.4 — `src/ble_service.h`

Key content — all UUIDs as named constants (FR-6.3), module API declarations:

```c
/* Custom BLE Peripheral Demo Service UUIDs */
#define BLE_SVC_UUID_VAL \
    BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde00)
#define BLE_CHAR_COUNTER_UUID_VAL \
    BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde01)
#define BLE_CHAR_COMMAND_UUID_VAL \
    BT_UUID_128_ENCODE(0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde02)

#define BLE_SVC_UUID          BT_UUID_DECLARE_128(BLE_SVC_UUID_VAL)
#define BLE_CHAR_COUNTER_UUID BT_UUID_DECLARE_128(BLE_CHAR_COUNTER_UUID_VAL)
#define BLE_CHAR_COMMAND_UUID BT_UUID_DECLARE_128(BLE_CHAR_COMMAND_UUID_VAL)

extern const struct bt_data ble_ad[];
extern const size_t         ble_ad_len;
extern const struct bt_data ble_sd[];
extern const size_t         ble_sd_len;

int  ble_service_init(void);
int  ble_service_notify_counter(uint32_t value);
int  ble_service_notify_response(const char *response, size_t len);
```

### Step 1.5 — `src/ble_service.c` (MOST CRITICAL FILE)

Structure (implement in this order):
1. `BT_GATT_SERVICE_DEFINE(periph_svc, ...)` with correct attribute layout (see §10 above).
2. Counter characteristic: `BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY`, `BT_GATT_PERM_READ`, CCC descriptor.
3. Command characteristic: `BT_GATT_CHRC_WRITE | BT_GATT_CHRC_NOTIFY`, `BT_GATT_PERM_WRITE`, CCC descriptor.
4. Two `ccc_cfg_changed` callbacks setting module-level `bool` flags.
5. `BT_CONN_CB_DEFINE(conn_cb)` with `.connected`, `.disconnected`, `.recycled` handlers.
6. `recycled` handler submits `adv_work` (k_work) to restart advertising.
7. Advertising data uses `BT_DATA_BYTES(BT_DATA_UUID128_ALL, BLE_SVC_UUID_VAL)` in scan data.

### Step 1.6 — `src/main.c` (Phase 1)

`LOG_MODULE_REGISTER(main, ...)` → `bt_enable(bt_ready_cb)` → in callback: `ble_service_init()`.

Create `src/counter.c` and `src/cmd_handler.c` as empty stubs returning 0.

### Step 1.7 — Build and Verify

```bash
NRFUTIL=/home/ozturk/dev/sdks/nrf/bin/nrfutil

# Build
$NRFUTIL toolchain-manager launch --ncs-version v3.2.4 -- \
  west build -b nrf54l15dk/nrf54l15/cpuapp \
  /home/ozturk/dev/firmware/nrf54l15_ble_peripheral

# Flash
$NRFUTIL toolchain-manager launch --ncs-version v3.2.4 -- west flash

# Serial monitor
python3 -m serial.tools.miniterm rfc2217://localhost:4003 115200
```

### Phase 1 Exit Criteria

| TC | Check |
|----|-------|
| TC-P1-01 | `west build` exits 0 with zero errors and zero warnings |
| TC-P1-02 | `west flash` reports verify OK |
| TC-P1-03 | UART prints `[BLE] Advertising started` within 2 s |
| TC-P1-04 | nRF Connect mobile scan shows `nRF54L15-Periph` |
| TC-P1-05 | Connect → services → UUID `12345678-…-de00` with two characteristics |
| TC-P1-06 | Disconnect → device re-appears in scan within 2 s |

---

## Phase 2 — Core Functionality

**Goal:** Counter READ + NOTIFY working; command WRITE + response NOTIFY working; multi-disconnect resilience.

### Additional Files to Create

```
src/
├── counter.h
├── counter.c        (full implementation)
├── cmd_handler.h
└── cmd_handler.c
```

### Step 2.1 — `src/counter.h`

```c
int      counter_init(void);
void     counter_reset(void);
uint32_t counter_get(void);
```

### Step 2.2 — `src/counter.c`

Implementation steps in order:
1. `static atomic_t counter_val = ATOMIC_INIT(0);` — atomic to avoid race between timer work handler (writes) and ATT read callback (reads).
2. `static struct k_work counter_notify_work;`
3. `static struct k_timer counter_timer;` — 1 Hz.
4. Timer expiry callback (ISR context): `atomic_inc(&counter_val)`, then `k_work_submit(&counter_notify_work)`.
5. Work handler (system workqueue context): reads atomic counter, calls `ble_service_notify_counter()`.
6. `counter_init()`: `k_timer_init`, `k_work_init`, `k_timer_start(K_SECONDS(1), K_SECONDS(1))`.

ATT read callback in `ble_service.c`:
```c
static ssize_t counter_read_cb(struct bt_conn *conn,
                                const struct bt_gatt_attr *attr,
                                void *buf, uint16_t len, uint16_t offset)
{
    uint32_t val = sys_cpu_to_le32((uint32_t)atomic_get(&counter_val));
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &val, sizeof(val));
}
```

### Step 2.3 — `src/cmd_handler.h`

```c
int cmd_handler_init(void);
/* buf is NOT null-terminated. Returns bytes written to resp_buf, or negative on error. */
int cmd_handler_process(const uint8_t *buf, uint16_t len,
                        char *resp_buf, size_t resp_max);
```

### Step 2.4 — `src/cmd_handler.c`

1. Validate `len >= 1 && len <= 20`.
2. Copy `buf` into a local null-terminated `char cmd[21]`.
3. If `memcmp(cmd, "reset", 5) == 0 && len == 5`: call `counter_reset()`, format `CMD:reset COUNTER_RESET`.
4. Otherwise: `snprintf(resp_buf, resp_max, "CMD:%.*s OK", (int)len, buf)`.
5. Log received command and response at INFO level.

Command write callback in `ble_service.c`:
```c
static ssize_t cmd_write_cb(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                             const void *buf, uint16_t len, uint16_t offset, uint8_t flags)
{
    if (len < 1 || len > 20) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    if (offset != 0) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }
    char resp[32];
    int resp_len = cmd_handler_process(buf, len, resp, sizeof(resp));
    if (resp_len > 0) {
        ble_service_notify_response(resp, resp_len);
    }
    return len;
}
```

### Step 2.5 — MTU exchange in `connected` callback

```c
static struct bt_gatt_exchange_params mtu_params = { .func = mtu_exchange_cb };

static void on_connected(struct bt_conn *conn, uint8_t err) {
    current_conn = bt_conn_ref(conn);
    bt_gatt_exchange_mtu(conn, &mtu_params);
    bt_conn_le_param_update(conn, BT_LE_CONN_PARAM(400, 800, 0, 400));
}
```

### Step 2.6 — Notify functions in `ble_service.c`

```c
int ble_service_notify_counter(uint32_t value)
{
    if (!counter_notify_enabled || !current_conn) {
        return -ENOTCONN;
    }
    uint32_t le_val = sys_cpu_to_le32(value);
    return bt_gatt_notify(current_conn, &periph_svc.attrs[2], &le_val, sizeof(le_val));
}

int ble_service_notify_response(const char *resp, size_t len)
{
    if (!cmd_notify_enabled || !current_conn) {
        return -ENOTCONN;
    }
    return bt_gatt_notify(current_conn, &periph_svc.attrs[5], resp, len);
}
```

### Step 2.7 — `src/main.c` updates

Add `counter_init()` and `cmd_handler_init()` calls from `bt_ready_cb`, after `ble_service_init()`.

### Phase 2 Exit Criteria

| TC | Check |
|----|-------|
| TC-P2-01 | READ Counter → 4-byte uint32 LE; value matches elapsed seconds |
| TC-P2-02 | Enable notifications → increment by 1 every ~1 s |
| TC-P2-03 | No subscribe → no spurious notify; READ still works |
| TC-P2-04 | Write `hello` → notification `CMD:hello OK` within 200 ms |
| TC-P2-05 | Write exactly 20 bytes → response received |
| TC-P2-06 | Write 21 bytes → ATT error, no notification |
| TC-P2-07 | Write `reset` → `CMD:reset COUNTER_RESET`; counter reverts to 0 |
| TC-P2-08 | Connect → disconnect × 3 → no reboot required |
| TC-P2-09 | UART shows connection, command, response, disconnect at INFO level |
| TC-EC-01 | Disconnect mid-notify → no crash, advertising resumes |
| TC-EC-03 | Write 0 bytes → error, no crash |

---

## Phase 3 — Power Optimisation & PPK2 Validation

**Goal:** BLE connection parameters at ≥ 500 ms interval, CPU deep sleep between events, annotated PPK2 trace.

### Step 3.1 — `prj.conf` additions

```kconfig
# ===== Power management =====
CONFIG_PM=y
CONFIG_PM_DEVICE=y
CONFIG_PM_DEVICE_RUNTIME=y

# ===== PPCP: Peripheral Preferred Connection Parameters =====
CONFIG_BT_GAP_PERIPHERAL_PREF_PARAMS=y
CONFIG_BT_PERIPHERAL_PREF_MIN_INT=400       # 400 * 1.25 ms = 500 ms
CONFIG_BT_PERIPHERAL_PREF_MAX_INT=800       # 800 * 1.25 ms = 1000 ms
CONFIG_BT_PERIPHERAL_PREF_LATENCY=0
CONFIG_BT_PERIPHERAL_PREF_TIMEOUT=400       # 400 * 10 ms = 4 s

# ===== For PPK2 measurement: disable logging to expose sleep floor =====
# CONFIG_LOG=n
# CONFIG_SERIAL=n
# CONFIG_CONSOLE=n
# CONFIG_UART_CONSOLE=n
```

### Step 3.2 — `boards/nrf54l15dk_nrf54l15_cpuapp.conf` additions

```kconfig
CONFIG_BT_RX_STACK_SIZE=2560
CONFIG_PM_DEVICE=y
CONFIG_PM_DEVICE_RUNTIME=y
```

### Step 3.3 — Advertising interval to 500 ms (in `ble_service.c`)

```c
static const struct bt_le_adv_param adv_param =
    BT_LE_ADV_PARAM_INIT(BT_LE_ADV_OPT_CONNECTABLE,
                          800,   /* min: 800 * 0.625 ms = 500 ms */
                          800,   /* max: same */
                          NULL);
```

### Step 3.4 — PPK2 Hardware Setup

1. Move DK "nRF Power Source" jumper to **External**.
2. Connect PPK2 between external supply and DK `VDD`/`GND`.
3. Set PPK2 source to **3.0 V**.
4. Disconnect J-Link USB from DK (J-Link draws ~5 mA, drowning sleep floor).
5. Open nRF Connect for Desktop → Power Profiler → sample at 100 kHz.

### Step 3.5 — Document in FSD Appendix 10.3

Capture and annotate:
- Advertising phase: periodic bursts at 500 ms intervals.
- Connected idle: periodic BLE events with sleep between.
- Sleep floor: current between events.

### Phase 3 Exit Criteria

| TC | Check |
|----|-------|
| TC-P3-01 | nRF Connect "Connection Parameters" shows interval ≥ 500 ms |
| TC-P3-02 | PPK2 trace shows periodic wakeups with sleep between |
| TC-P3-03 | Advertising phase average < 1 mA at 500 ms interval |
| TC-P3-04 | Sleep floor current measured and documented |
| TC-P3-05 | Connected idle average < advertising average |
| TC-P3-06 | All Phase 2 TCs re-run and still pass |

---

## Implementation Order Summary

```
Phase 1:
  1. CMakeLists.txt
  2. prj.conf (Phase 1 values)
  3. boards/nrf54l15dk_nrf54l15_cpuapp.conf
  4. src/ble_service.h          ← MUST be correct before anything else
  5. src/ble_service.c          ← MOST CRITICAL file
  6. src/main.c
  7. src/counter.c (stub)
  8. src/cmd_handler.c (stub)
  → Build, flash, verify TC-P1-01 to TC-P1-06

Phase 2:
  9.  src/counter.h + src/counter.c (full implementation)
  10. src/cmd_handler.h + src/cmd_handler.c
  11. src/ble_service.c (add read cb, write cb, MTU exchange, notify functions)
  12. src/main.c (call counter_init, cmd_handler_init)
  → Build, flash, verify TC-P2-01 to TC-P2-09 + TC-EC-01, TC-EC-03

Phase 3:
  13. prj.conf (add PM, PPCP, advertising interval Kconfigs)
  14. boards/nrf54l15dk_nrf54l15_cpuapp.conf (add PM_DEVICE_RUNTIME)
  15. src/ble_service.c (advertising interval param, le_param_updated callback)
  16. PPK2 setup and measurement
  17. FSD Appendix 10.3 annotation
  → Verify TC-P3-01 to TC-P3-06
```

---

## Critical Kconfig Symbols — nRF54L15-Specific vs Generic

| Symbol | Scope | Notes |
|--------|-------|-------|
| `CONFIG_BT_LL_SOFTDEVICE=y` | nRF54LX-specific (auto-selected) | Do NOT add to prj.conf — it is the default |
| `CONFIG_MPSL` | Auto-selected with BT_LL_SOFTDEVICE | Do not add manually |
| `CONFIG_ZERO_LATENCY_IRQS` | Auto-selected for nRF54LX | Required by SDC timing |
| `CONFIG_BT_RX_STACK_SIZE=2560` | nRF54LX override | 2048 bytes default; 2560 for margin |
| `CONFIG_PM_DEVICE_RUNTIME=y` | Generic Zephyr; used by nRF54L15 board overlay | Allows peripheral drivers to be individually suspended |
| `CONFIG_BT_PERIPHERAL_PREF_MIN_INT` | Generic Zephyr BLE | NOT `BT_GAP_PERIPHERAL_PREF_MIN_INT` |
| `CONFIG_SOC_NRF_FORCE_CONSTLAT` | nRF54LX-specific | Do NOT enable — it prevents deep sleep |

---

## Warnings and Pitfalls

1. **Do not call `bt_gatt_notify` from `k_timer` callback.** The timer fires in ISR context. Always submit a `k_work` item and notify from the work handler.

2. **Do not restart advertising from `disconnected` callback.** Use the `recycled` callback. Restarting in `disconnected` is a race condition — `bt_le_adv_start` will return `-ENOTSUP` or `-ENOMEM`.

3. **`bt_conn_ref` in `connected`, `bt_conn_unref` in `disconnected`.** If you store `current_conn`, ref it on connect and unref on disconnect. Check for NULL in the timer work handler before calling notify.

4. **`BT_GATT_SERVICE_DEFINE` is a compile-time macro.** The attribute array is in `.rodata`. `ble_service_init()` is only for starting advertising, not registering the GATT service.

5. **UUID byte order:** `BT_UUID_128_ENCODE(a, b, c, d, e)` handles byte reversal for you. Pass canonical UUID fields in network (big-endian) order. Do not manually reverse.

6. **PPCP vs active parameter update.** The PPCP characteristic is advisory. `bt_conn_le_param_update()` sends an active L2CAP request. iOS may ignore requests for intervals > 30 ms in some OS versions — document the actual negotiated value; this is a central constraint, not a firmware bug.

7. **`CONFIG_PM=y` and the UART.** The UART peripheral holds a clock active during idle, masking the sleep floor in PPK2 traces. Disable logging (`CONFIG_LOG=n`) for power measurement builds.

8. **MTU and 27-byte response.** With `CONFIG_BT_L2CAP_TX_MTU=247`, the 27-byte response fits. If a central stays at default MTU 23, `bt_gatt_notify` will return an error — log a warning rather than crash, and document this edge case.
