# nRF54L15 BLE Peripheral

A clean, well-documented BLE 5.4 peripheral firmware reference for the Nordic nRF54L15-DK, built on Zephyr RTOS via nRF Connect SDK.

Exposes a custom GATT service with a **1 Hz counter characteristic** (READ + NOTIFY) and a **command characteristic** (WRITE + NOTIFY response). Tuned for low-power operation with deep sleep between BLE events.

---

## Features

- BLE 5.4 advertising and connection on nRF54L15 (single-core, SoftDevice Controller)
- Custom 128-bit GATT service with two characteristics
- Counter increments every second via `k_timer` → `k_work` → `bt_gatt_notify` (ISR-safe pattern)
- Command write (≤ 20 bytes) returns a text response notification within 200 ms
- Connection parameter negotiation: ≥ 500 ms interval for low-power idle
- Advertising restarts automatically after disconnect via `recycled` connection callback
- Zephyr power management (`CONFIG_PM`) enabled — CPU deep sleep between BLE events
- All events logged at INFO level over UART (115200 baud)

---

## Hardware

| Item | Detail |
|------|--------|
| Board | nRF54L15-DK |
| MCU | Nordic nRF54L15 (Cortex-M33, 1.5 MB flash, 256 KB RAM) |
| BLE | Integrated BLE 5.4, single-protocol |
| SDK | nRF Connect SDK v3.2.4 / Zephyr v4.2 |
| Build target | `nrf54l15dk/nrf54l15/cpuapp` |

---

## GATT Service

| UUID | Type | Properties |
|------|------|------------|
| `12345678-1234-5678-1234-56789abcde00` | Service | — |
| `12345678-1234-5678-1234-56789abcde01` | Counter | READ, NOTIFY — uint32 LE, seconds since boot |
| `12345678-1234-5678-1234-56789abcde02` | Command | WRITE, NOTIFY — UTF-8 text ≤ 20 bytes in, text response out |

### Command responses

| Write payload | Notification response |
|---------------|-----------------------|
| Any text ≤ 20 B | `CMD:<text> OK` |
| `reset` | `CMD:reset COUNTER_RESET` (resets counter to 0) |
| > 20 bytes | ATT error `0x0D` (Attribute Value Length Exceeded) |

---

## Project Structure

```
├── CMakeLists.txt
├── prj.conf                          # Kconfig: BLE, MTU, power management, PPCP
├── boards/
│   └── nrf54l15dk_nrf54l15_cpuapp.conf   # Board-specific overrides
└── src/
    ├── main.c                        # Entry point, BLE init
    ├── ble_service.c / .h            # GATT service, advertising, connection handling
    ├── counter.c / .h                # 1 Hz timer → work queue → notify
    └── cmd_handler.c / .h            # Command processor
```

---

## Build

Requires nRF Connect SDK v3.2.4 installed via `nrfutil toolchain-manager`.

```bash
# Set toolchain paths
TC=/path/to/nrfutil/toolchain
NCS=/path/to/ncs

# Build
cd $NCS && $TC/nrfutil toolchain-manager launch --ncs-version v3.2.4 -- \
  west build -b nrf54l15dk/nrf54l15/cpuapp \
  -s /path/to/nrf54l15_ble_peripheral \
  --build-dir /path/to/nrf54l15_ble_peripheral/build
```

Expected output:
```
Memory region    Used Size   Region Size   %age Used
         FLASH:    152372 B      1428 KB     10.42%
           RAM:     37108 B       188 KB     19.28%
```

---

## Flash

```bash
cd $NCS && $TC/nrfutil toolchain-manager launch --ncs-version v3.2.4 -- \
  west flash --build-dir /path/to/nrf54l15_ble_peripheral/build
```

Or with nrfjprog directly:

```bash
nrfjprog --program build/merged.hex --chiperase --verify --reset
```

---

## Serial Monitor

The Zephyr console appears on the **second CDC ACM port** of the nRF54L15-DK (USB interface `02` → typically `ttyACM1`).

```bash
python3 -m serial.tools.miniterm /dev/ttyACM1 115200
```

Expected boot log:

```
*** Booting nRF Connect SDK v3.2.4 ***
[00:00:00.977] <inf> main: nRF54L15 BLE Peripheral starting
[00:00:00.979] <inf> main: nRF54L15 BLE Peripheral — Bluetooth ready
[00:00:00.979] <inf> counter: Counter started
[00:00:00.980] <inf> ble_service: [BLE] Advertising started
```

---

## Usage with nRF Connect

1. Open **nRF Connect** (mobile or desktop) and scan — find `nRF54L15-Periph`
2. Connect → expand the custom service (`...de00`)
3. **Counter**: tap the notify (bell) icon → values increment every second; tap READ for the current value
4. **Command**: enable notifications, then write up to 20 bytes of ASCII text → response notification appears

---

## Power Management

Phase 3 tunes the firmware for minimum idle current:

| Parameter | Value |
|-----------|-------|
| Advertising interval | 500 ms |
| Connection interval (requested) | 500–1000 ms |
| Slave latency | 0 |
| Supervision timeout | 4 s |
| Zephyr PM | `CONFIG_PM=y`, `CONFIG_PM_DEVICE_RUNTIME=y` |

For PPK2 current measurement, uncomment the log-disable block in `prj.conf`:

```kconfig
# CONFIG_LOG=n
# CONFIG_SERIAL=n
# CONFIG_CONSOLE=n
# CONFIG_UART_CONSOLE=n
```

Then set the DK "nRF Power Source" jumper to **External**, connect PPK2 inline, and disconnect the J-Link USB cable before sampling.

---

## Implementation Phases

| Phase | Description | Status |
|-------|-------------|--------|
| 1 | Clean build, BLE advertising, GATT skeleton | Done |
| 2 | Counter READ/NOTIFY, command WRITE/response NOTIFY | Done |
| 3 | Power management, 500 ms advertising, PPCP, PPK2 validation | Done (SW) / PPK2 TBD |

See [`Documents/implementation-plan.md`](Documents/implementation-plan.md) for architectural decisions and gotchas specific to nRF54L15 + NCS v3.x.

---

## Key Zephyr Patterns Used

- **Timer → work queue → notify**: `k_timer` fires in ISR; `k_work_submit` defers `bt_gatt_notify` to the system workqueue thread
- **Advertising restart**: uses the `recycled` connection callback (not `disconnected`) to avoid `-ENOMEM` race
- **Atomic counter**: `atomic_t` protects the counter value between the timer ISR and the ATT read callback
- **MTU**: `CONFIG_BT_L2CAP_TX_MTU=247` allows the 27-byte command response to fit in a single notification

---

## License

MIT
