# nRF54L15 BLE Peripheral — Functional Specification Document (FSD)

**Version**: 1.0  
**Date**: 2026-05-01  
**Board**: Nordic nRF54L15-DK (SLOT3)  
**RTOS**: Zephyr RTOS (via nRF Connect SDK)  
**Status**: Draft

---

## 1. System Overview

### 1.1 Purpose

This project implements a clean, well-documented BLE peripheral firmware reference on the Nordic nRF54L15 development kit using Zephyr RTOS. It is intended as both a functional device and a readable reference implementation for Zephyr BLE stack usage.

### 1.2 Problem Statement

Developers targeting the nRF54L15 need a production-quality, low-power BLE peripheral starting point that demonstrates correct Zephyr GATT service structure, power-optimised connection parameters, and measurable deep-sleep behaviour. Existing samples in the NCS repository are either too minimal (no real GATT logic) or too complex (multi-service, complex event handling).

### 1.3 Users / Stakeholders

| Stakeholder | Role |
|-------------|------|
| Firmware developer | Primary — reads code as reference, flashes to DK |
| nRF Connect mobile user | Connects, reads counter, sends commands |
| PPK2 operator | Captures current traces to validate power budget |

### 1.4 Goals

- Demonstrate BLE 5.4 advertising, connection, and GATT service on nRF54L15 under Zephyr.
- Expose a read-only counter characteristic (increments every second) and a write-with-response command characteristic (≤ 20 bytes in, text response out).
- Tune BLE connection parameters for low power: ≥ 500 ms connection interval when idle.
- Enable aggressive deep sleep between BLE events — measurable with Nordic PPK2.
- Keep code clean and well-commented so it serves as a reference implementation.

### 1.5 Non-Goals

- Multi-connection support (single central only).
- OTA firmware update.
- BLE bonding / pairing / security (open, no authentication).
- Persistent storage of counter or command history.
- Mobile application development (nRF Connect app used as-is).

### 1.6 High-Level System Flow

```
[nRF54L15-DK]                          [nRF Connect Mobile App]
   |                                            |
   |--- BLE Advertising (custom name) -------> |
   |<-- Connect request ----------------------- |
   |--- Connection established --------------> |
   |                                            |
   |--- Counter NOTIFY (every 1 s) ----------> |
   |<-- Counter READ request ------------------ |
   |--- Counter value (uint32) -------------> |
   |                                            |
   |<-- Command WRITE (text ≤ 20 B) ---------- |
   |--- Response NOTIFY (text) -------------> |
   |                                            |
   |   [deep sleep between BLE events]         |
   |                                            |
   |<-- Disconnect ---------------------------- |
   |--- Resume advertising -----------------> |
```

---

## 2. System Architecture

### 2.1 Logical Architecture

The firmware consists of four logical subsystems:

| Subsystem | Responsibility |
|-----------|----------------|
| **BLE Stack** | Advertising, connection management, ATT/GATT server |
| **GATT Service** | Custom service with counter and command characteristics |
| **Counter Module** | 1 Hz timer, increments uint32 counter, triggers GATT notify |
| **Command Handler** | Receives write payloads, processes command, sends response notify |

At runtime, the BLE stack runs on the Zephyr cooperative scheduler. The counter module uses a `k_timer` to fire every second; its callback posts a work item to a dedicated work queue, which updates the characteristic value and sends a notification if a client is subscribed. The command handler operates entirely within the ATT write callback — no separate thread required.

### 2.2 Hardware / Platform Architecture

| Component | Detail |
|-----------|--------|
| **MCU** | Nordic nRF54L15 (Cortex-M33, 1.5 MB flash, 256 KB RAM) |
| **Dev Kit** | nRF54L15-DK (SLOT3 on workbench) |
| **BLE** | Integrated BLE 5.4 radio, single-protocol |
| **Power** | USB-powered via DK; PPK2 inline for current measurement |
| **Debug** | J-Link on-board; SWD; serial via VCOM0 at 115200 baud |
| **Workbench** | SLOT3 — symlink `/dev/bench_nrf51`, RFC2217 port 4003, GDB port 3335 |

**PPK2 Integration**: Nordic Power Profiler Kit II is placed inline between the DK's external power connector and the target VDD rail. The DK's "nRF Power Source" jumper must be set to "External" when measuring. PPK2 current source is set to match the DK's nominal supply voltage (3.0 V or 1.8 V depending on jumper configuration).

### 2.3 Software Architecture

**Toolchain**: nRF Connect SDK (NCS) with Zephyr RTOS; built using `west`.

**Build target**: `nrf54l15dk/nrf54l15/cpuapp`

**Key source files** (to be created under `~/dev/firmware/nrf54l15_ble_peripheral/`):

```
nrf54l15_ble_peripheral/
├── CMakeLists.txt
├── prj.conf                  # Kconfig: BLE, power, logging
├── Kconfig                   # (optional app-level Kconfig)
├── src/
│   ├── main.c                # Init, BLE setup, advertising start
│   ├── ble_service.c/h       # Custom GATT service definition
│   ├── counter.c/h           # 1 Hz counter + notify logic
│   └── cmd_handler.c/h       # Command write handler + response
└── boards/
    └── nrf54l15dk_nrf54l15_cpuapp.conf   # (optional board overlay)
```

**Boot sequence**:
1. Zephyr kernel init
2. BLE host stack init (via `BT_READY` callback)
3. GATT service registered (static macro at build time)
4. Advertising started (non-connectable → connectable)
5. Counter timer started (1 Hz, work queue)
6. Kernel enters idle → deep sleep between events

**Persistence**: None. Counter resets on reboot. No NVS used.

**Logging**: Zephyr `LOG_MODULE_REGISTER` per module, output via UART (VCOM0). Log level: `INFO` by default, configurable via `prj.conf`.

---

## 3. Implementation Phases

### 3.1 Phase 1 — Infrastructure Foundation

**Scope**: Establish the Zephyr project, build system, and BLE advertising. Device is discoverable but not yet connectable with a functional GATT service.

**Deliverables**:
- `west` project builds cleanly for `nrf54l15dk/nrf54l15/cpuapp`
- Device advertises with custom name (`nRF54L15-Periph`) at 100 ms interval
- Device visible in nRF Connect mobile scan
- Serial log shows advertising start message
- GATT service skeleton (service + two characteristic placeholders) registers without error

**Exit Criteria**:
- `west build` succeeds with zero errors and zero warnings
- `west flash` programs the DK
- nRF Connect mobile scan shows `nRF54L15-Periph` in the device list
- UART log at 115200 prints `[BLE] Advertising started`
- Connection can be established (even if characteristics return placeholder values)

**Dependencies**: NCS toolchain installed (`~/ncs/`), DK connected as SLOT3.

---

### 3.2 Phase 2 — Core Functionality

**Scope**: Implement the counter characteristic (notify + read), the command characteristic (write-with-response + response notify), and correct GATT UUIDs.

**Deliverables**:
- Counter characteristic returns current uint32 value on READ
- Counter characteristic sends NOTIFY every second when a client is subscribed
- Command characteristic accepts ≤ 20-byte UTF-8 write; device responds via a response NOTIFY on the same characteristic (or a dedicated response characteristic)
- Advertising resumes automatically after disconnection
- All GATT operations logged at INFO level

**Exit Criteria**:
- nRF Connect mobile shows counter incrementing every second in the notification feed
- nRF Connect mobile can read counter value manually and see a valid uint32 (little-endian)
- Writing `hello` to command characteristic produces a response notification `CMD:hello OK` (or equivalent)
- Writing more than 20 bytes is rejected with ATT error `0x0D` (attribute too long)
- Disconnecting and reconnecting works three times without reboot

**Dependencies**: Phase 1 complete.

---

### 3.3 Phase 3 — Power Optimisation & PPK2 Validation

**Scope**: Tune BLE connection parameters for minimum idle power, configure Zephyr power management for deep sleep between events, and capture PPK2 current traces validating all three power phases.

**Deliverables**:
- Connection parameters negotiated to ≥ 500 ms interval, ≤ 10 ms slave latency slots unused, supervisor timeout 4 s
- Zephyr `CONFIG_PM=y`, `CONFIG_PM_DEVICE=y` enabled; CPU enters lowest available sleep state between BLE events
- Advertising interval set to 500 ms (balance discoverability and power)
- PPK2 screenshot or exported CSV showing:
  - Advertising phase peak current and average
  - Connected idle phase average current (sleep dominant)
  - Sleep floor current (between advertising or BLE events)
- Measured values annotated in Appendix 10.3

**Exit Criteria**:
- nRF Connect mobile shows connection interval ≥ 500 ms in the connection parameters tab
- PPK2 "Energy" view shows distinct advertising pulses, connected idle baseline, and sleep floor
- Connected idle average current is lower than advertising average current
- Sleep floor current is < 100 µA (target: single-digit µA at DK level, acknowledge DK regulator overhead)
- All Phase 2 functionality still passes after power config changes

**Dependencies**: Phase 2 complete. PPK2 connected inline.

---

## 4. Functional Requirements

### 4.1 Functional Requirements (FR)

#### FR-1: BLE Advertising

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-1.1 | Must | The device shall advertise as a connectable BLE peripheral with the local name `nRF54L15-Periph`. |
| FR-1.2 | Must | The device shall include the custom service UUID in the advertising payload (AD type: Complete List of 128-bit UUIDs). |
| FR-1.3 | Must | The device shall resume advertising automatically within 2 seconds of a BLE disconnection. |
| FR-1.4 | Should | The advertising interval shall be configurable via `prj.conf`; default 500 ms (Phase 3) / 100 ms (Phase 1 only). |
| FR-1.5 | Should | The device shall log `[BLE] Advertising started` and `[BLE] Advertising stopped` at INFO level. |

#### FR-2: BLE Connection Management

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-2.1 | Must | The device shall accept a single BLE connection from any central device. |
| FR-2.2 | Must | The device shall log connection and disconnection events including peer address and disconnect reason. |
| FR-2.3 | Must | The device shall request preferred connection parameters of ≥ 500 ms interval, 0 slave latency, 4 s supervision timeout after connection is established. |
| FR-2.4 | Should | The device shall tolerate parameter negotiation failures and continue operating with whatever parameters the central accepts. |

#### FR-3: GATT Service — Counter Characteristic

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-3.1 | Must | The device shall expose a custom GATT service with UUID `12345678-1234-5678-1234-56789abcde00`. |
| FR-3.2 | Must | The service shall contain a Counter characteristic (UUID `12345678-1234-5678-1234-56789abcde01`) with properties: READ, NOTIFY. |
| FR-3.3 | Must | The counter value shall be an unsigned 32-bit integer, little-endian, starting at 0 on boot. |
| FR-3.4 | Must | The counter shall increment by 1 every second using a Zephyr `k_timer`. |
| FR-3.5 | Must | The device shall send a GATT notification on the Counter characteristic every second when a client has enabled notifications (CCCD written). |
| FR-3.6 | Should | If no client is subscribed, the counter shall still increment but notifications shall not be sent. |
| FR-3.7 | Should | A READ of the Counter characteristic shall return the current counter value at the time of the read. |

#### FR-4: GATT Service — Command Characteristic

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-4.1 | Must | The service shall contain a Command characteristic (UUID `12345678-1234-5678-1234-56789abcde02`) with properties: WRITE, NOTIFY. |
| FR-4.2 | Must | The Command characteristic shall accept WRITE operations of 1 to 20 bytes of UTF-8 text. |
| FR-4.3 | Must | Write payloads exceeding 20 bytes shall be rejected with ATT error `0x0D` (Attribute Value Length Exceeded). |
| FR-4.4 | Must | Upon receiving a valid write, the device shall send a NOTIFY on the Command characteristic containing a text response within 200 ms. |
| FR-4.5 | Must | The response format shall be `CMD:<received_text> OK` (e.g., input `hello` → response `CMD:hello OK`). |
| FR-4.6 | Should | The device shall log each received command and its response at INFO level. |
| FR-4.7 | May | If the write text exactly equals `reset`, the device shall reset the counter to 0 and respond `CMD:reset COUNTER_RESET`. |

#### FR-5: Power Management

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-5.1 | Must | Zephyr power management (`CONFIG_PM=y`) shall be enabled to allow the CPU to enter sleep between BLE events. |
| FR-5.2 | Must | The device shall enter the deepest available sleep state during idle periods between BLE connection events. |
| FR-5.3 | Should | Sleep behaviour shall be verified with Nordic PPK2 and current values documented in the FSD Appendix. |
| FR-5.4 | Should | The firmware shall not use busy-wait loops (`k_busy_wait`) in the main execution path. |

#### FR-6: Code Quality

| ID | Priority | Requirement |
|----|----------|-------------|
| FR-6.1 | Must | Each source module shall contain a file-level comment describing its responsibility. |
| FR-6.2 | Must | Each public function shall have a brief inline comment describing its purpose and key parameters. |
| FR-6.3 | Must | All custom GATT UUIDs shall be defined as named constants in a shared header. |
| FR-6.4 | Should | The BLE event callback shall route events to clearly named handler functions rather than a large switch block. |

---

### 4.2 Non-Functional Requirements (NFR)

| ID | Priority | Requirement |
|----|----------|-------------|
| NFR-1.1 | Must | The firmware shall build with zero errors and zero warnings using the NCS toolchain (`west build`). |
| NFR-1.2 | Must | Counter notification latency shall be ≤ 100 ms from timer expiry to ATT notification sent (excluding BLE connection interval delay). |
| NFR-1.3 | Must | Command response notification shall be sent within 200 ms of the ATT WRITE confirmation. |
| NFR-2.1 | Should | Connected idle average current (PPK2) shall be lower than advertising average current. |
| NFR-2.2 | Should | Sleep floor current (PPK2, DK level) shall be ≤ 100 µA. |
| NFR-3.1 | Should | The UART log at 115200 baud shall not introduce measurable power overhead in the PPK2 trace during the idle phase. (Log verbosity may be reduced for power measurement.) |
| NFR-4.1 | Must | The code shall follow Zephyr coding style (snake_case, Kconfig for all tunable values, no magic numbers). |
| NFR-4.2 | Should | Each module shall be ≤ 200 lines of C excluding blank lines and comments. |

---

### 4.3 Constraints

- **Platform**: nRF54L15-DK only. The nRF54L15 exposes a single application core (`cpuapp`); the radio core (`cpurad`) is managed automatically by the BLE softdevice controller built into NCS.
- **NCS version**: The project shall target the NCS version installed at `~/ncs/` (currently v3.x or later as installed). The `west.yml` manifest shall pin the NCS version used.
- **BLE only**: No WiFi, no Thread, no Zigbee. Single-protocol BLE.
- **No pairing**: BLE security mode 1, level 1 (no authentication, no encryption). Explicitly documented in code comments.
- **PPK2 measurement**: The DK's on-board regulator introduces baseline current that will be visible in PPK2 traces. Measurements shall note this overhead and where possible isolate nRF54L15 current from regulator quiescent current.

---

## 5. Risks, Assumptions & Dependencies

| # | Type | Description | Likelihood | Impact | Mitigation |
|---|------|-------------|------------|--------|------------|
| R-1 | Technical | nRF54L15 BLE controller on `cpurad` requires specific NCS version — older NCS may not support it | Medium | High | Pin NCS version; verify `west update` against Nordic release notes |
| R-2 | Technical | PPK2 inline measurement on nRF54L15-DK requires cutting the power jumper — incorrect setup shows flat 0 µA or DK regulator current only | Medium | High | Document exact DK jumper configuration in Appendix |
| R-3 | Technical | Connection parameter negotiation: iOS/Android centrals may not honour requested ≥ 500 ms intervals (Apple min is 15 ms, Android varies) | Medium | Medium | Document actual negotiated interval from nRF Connect app; this is a central constraint, not a firmware bug |
| R-4 | Technical | GATT NOTIFY requires CCCD to be written by client — if client does not enable notifications, counter notifications silently not sent | Low | Low | Log CCCD subscription state change; document in Appendix usage notes |
| R-5 | Power | DK on-board JLink debugger draws current when connected via USB — disconnecting JLink USB isolates nRF54L15 for clean PPK2 measurement | High | Medium | Power the DK via PPK2 external supply with JLink disconnected for final measurement; note this in procedure |
| A-1 | Assumption | NCS is installed at `~/ncs/` and `west` is on PATH (assumed) |
| A-2 | Assumption | nRF Connect mobile app (iOS or Android) is available for functional testing (assumed) |
| A-3 | Assumption | Nordic PPK2 is available and its software (nRF Connect for Desktop → Power Profiler) is installed on the workbench machine (assumed) |
| A-4 | Assumption | SLOT3 symlink `/dev/bench_nrf51` is correctly configured in workbench udev rules (assumed per CLAUDE.md) |

---

## 6. Interface Specifications

### 6.1 External Interfaces

#### BLE Advertising Payload

| Field | Value |
|-------|-------|
| AD Type: Flags | `0x06` (LE General Discoverable, BR/EDR not supported) |
| AD Type: Complete Local Name | `nRF54L15-Periph` |
| AD Type: Complete 128-bit UUID List | Custom Service UUID (see §6.3) |
| Advertising interval | 500 ms (Phase 3) |
| TX Power | Default (0 dBm, assumed) |

#### UART Debug Interface

| Parameter | Value |
|-----------|-------|
| Port | VCOM0 → `/dev/bench_nrf51` → RFC2217 port 4003 |
| Baud | 115200 |
| Format | 8N1 |
| Log format | Zephyr default: `[timestamp] <level> <module>: message` |

### 6.2 Internal Interfaces

| Interface | Mechanism | Description |
|-----------|-----------|-------------|
| Counter → GATT | `k_work` posted from `k_timer` callback | Timer callback posts work item; work handler updates characteristic value and calls `bt_gatt_notify` |
| BLE callbacks → Command Handler | Direct function call in ATT write callback | `ble_service.c` calls `cmd_handler_process(data, len)` synchronously |
| Command Handler → GATT | Return value + `bt_gatt_notify` | Handler formats response string and notifies via Command characteristic |

### 6.3 Data Models / Schemas

#### Custom GATT Service

| UUID | Type | Description |
|------|------|-------------|
| `12345678-1234-5678-1234-56789abcde00` | Service | Custom BLE Peripheral Demo Service |
| `12345678-1234-5678-1234-56789abcde01` | Characteristic | Counter — READ + NOTIFY, uint32 LE |
| `12345678-1234-5678-1234-56789abcde02` | Characteristic | Command — WRITE + NOTIFY, UTF-8 text ≤ 20 bytes |

#### Counter Characteristic Value

```
Byte:  [0]   [1]   [2]   [3]
       LSB                MSB
       uint32, little-endian, seconds since boot
```

#### Command Characteristic Write Payload

```
Byte:  [0 .. N-1]   where 1 ≤ N ≤ 20
       UTF-8 text command (no null terminator required)
```

#### Command Characteristic Notify (Response) Payload

```
Format: "CMD:<command_text> OK\0"   (null terminator optional)
Max length: 26 bytes ("CMD:" + 20 + " OK" = 27, fits in default ATT MTU of 23 with BLE header)
```

> **Note**: If ATT MTU is negotiated higher, the response fits trivially. If MTU remains at 23 bytes (default), the response `CMD:` (4) + 20 (cmd) + ` OK` (3) = 27 bytes exceeds default payload of 20 bytes. Either limit accepted command to 13 bytes, or negotiate MTU. The implementation shall request MTU exchange on connection and truncate response to fit — behaviour shall be documented in code comments.

### 6.4 Commands / Opcodes

| Command Text | Response | Notes |
|--------------|----------|-------|
| Any UTF-8 string ≤ 20 B | `CMD:<text> OK` | General echo-back |
| `reset` | `CMD:reset COUNTER_RESET` | Resets counter to 0 [May] |
| Any string > 20 B | ATT error `0x0D` | Rejected at ATT layer |

---

## 7. Operational Procedures

### 7.1 Build & Flash

```bash
# Source NCS environment
source ~/ncs/zephyr/zephyr-env.sh   # or use west directly if on PATH

# Navigate to project
cd ~/dev/firmware/nrf54l15_ble_peripheral

# Build
west build -b nrf54l15dk/nrf54l15/cpuapp

# Flash (DK connected as SLOT3, J-Link on-board)
west flash
# or
nrfjprog --program build/zephyr/zephyr.hex --chiperase --verify --reset
```

### 7.2 Serial Monitor

```bash
# Via workbench RFC2217 proxy (SLOT3)
python3 -m serial.tools.miniterm rfc2217://localhost:4003 115200

# Or via pyserial directly if symlink available
python3 -m serial.tools.miniterm /dev/bench_nrf51 115200
```

Expected boot log:
```
[00:00:00.012] <inf> main: nRF54L15 BLE Peripheral starting
[00:00:00.045] <inf> ble_service: GATT service registered
[00:00:00.046] <inf> main: Bluetooth initialised
[00:00:00.047] <inf> main: [BLE] Advertising started
```

### 7.3 Normal Operation

1. Flash firmware and observe boot log.
2. Open nRF Connect on mobile → scan → find `nRF54L15-Periph`.
3. Tap **Connect** → services list appears.
4. Expand custom service (UUID `12345678-...de00`).
5. Enable notifications on Counter characteristic → values increment every second.
6. Tap READ on Counter → current value shown in hex (uint32 LE).
7. Write up to 20 bytes of ASCII text to Command characteristic → notification appears with `CMD:<text> OK`.

### 7.4 PPK2 Current Measurement Procedure

1. Set DK "nRF Power Source" jumper to **External** (removes USB power from nRF54L15 VDD).
2. Connect PPK2 between external supply and DK `VDD` / `GND` pins.
3. Set PPK2 source voltage to **3.0 V** (or 1.8 V per DK silk-screen indication).
4. Disconnect J-Link USB cable from DK (reduces baseline current from on-board debugger).
5. Connect PPK2 USB to workbench — open **nRF Connect for Desktop → Power Profiler**.
6. Start sampling at **100 kHz**.
7. Observe phases:
   - **Advertising phase**: periodic bursts (~3–5 mA peak, ~500 µA average at 500 ms interval).
   - **Connected idle phase**: regular BLE events at connection interval, with deep sleep between.
   - **Sleep floor**: current between advertising or connection events.
8. Export CSV or screenshot showing all three phases with cursors annotated.

### 7.5 Recovery

| Situation | Action |
|-----------|--------|
| Device not visible in scan | Check UART log — advertising should be logged; reflash if silent |
| Counter not incrementing | Verify CCCD notification enabled in nRF Connect; check UART log for timer firing |
| Build failure | Run `west update` to sync NCS; check `prj.conf` Kconfig symbols against NCS version |
| Flash fails | Ensure DK is in normal mode (not MCUBoot DFU); press RESET button then re-flash |
| PPK2 reads 0 µA | Jumper still on USB power — verify "nRF Power Source" jumper position |

---

## 8. Verification & Validation

### 8.1 Phase 1 Verification

| Test ID | Feature | Procedure | Success Criteria |
|---------|---------|-----------|-----------------|
| TC-P1-01 | Build | `west build -b nrf54l15dk/nrf54l15/cpuapp` | Exit code 0, no errors, no warnings |
| TC-P1-02 | Flash | `west flash` | `nrfjprog` reports "Programming" and "Verify OK" |
| TC-P1-03 | Boot log | Connect serial monitor at 115200 | Log shows `Advertising started` within 2 s of boot |
| TC-P1-04 | BLE discovery | Scan with nRF Connect mobile | Device `nRF54L15-Periph` visible in scan list |
| TC-P1-05 | GATT skeleton | Connect and enumerate services | Custom service UUID `...de00` appears; two characteristics listed |
| TC-P1-06 | Reconnect | Connect → disconnect → scan again | Device re-appears in scan within 2 s |

### 8.2 Phase 2 Verification

| Test ID | Feature | Procedure | Success Criteria |
|---------|---------|-----------|-----------------|
| TC-P2-01 | Counter READ | Connect → READ Counter characteristic | Returns 4-byte uint32 LE value matching elapsed seconds |
| TC-P2-02 | Counter NOTIFY | Enable notifications on Counter | New value received every ~1 s; increments by 1 |
| TC-P2-03 | Counter no-sub | Connect, do NOT enable notifications | No spurious notifications; counter still increments (verify via READ) |
| TC-P2-04 | Command write | Write `hello` (5 bytes) to Command characteristic | Notification `CMD:hello OK` received within 200 ms |
| TC-P2-05 | Command max size | Write exactly 20 bytes (ASCII) | Response notification received with full 20-char echo |
| TC-P2-06 | Command oversize | Write 21 bytes | ATT error response, no notification |
| TC-P2-07 | Command reset | Write `reset` | Notification `CMD:reset COUNTER_RESET`; subsequent counter reads start from 0 [May] |
| TC-P2-08 | Multi-disconnect | Connect → disconnect × 3 | Device re-advertises each time; no reboot needed |
| TC-P2-09 | UART logging | Monitor UART during connect/write | Events logged at INFO level for connection, commands, disconnection |

### 8.3 Phase 3 Verification

| Test ID | Feature | Procedure | Success Criteria |
|---------|---------|-----------|-----------------|
| TC-P3-01 | Connection interval | Connect, check nRF Connect "Connection Parameters" | Interval ≥ 500 ms shown |
| TC-P3-02 | Deep sleep | PPK2 trace while connected idle | Visible sleep intervals between BLE events; waveform shows periodic wakeups only |
| TC-P3-03 | Advertising current | PPK2 trace while advertising | Periodic bursts visible; average current < 1 mA at 500 ms interval |
| TC-P3-04 | Sleep floor | PPK2 — zoom between advertising pulses | Sleep current measured and documented |
| TC-P3-05 | Connected idle < advertising | Compare PPK2 averages | Connected idle average current < advertising phase average |
| TC-P3-06 | Phase 2 regression | Re-run TC-P2-01..09 after power config | All still pass |

### 8.4 Edge Case Tests

| Test ID | Feature | Procedure | Success Criteria |
|---------|---------|-----------|-----------------|
| TC-EC-01 | Disconnect mid-notify | Enable counter notify, then force disconnect | No crash; UART logs disconnection; advertising resumes |
| TC-EC-02 | Rapid connect/disconnect | Connect → immediately disconnect × 10 | No crash, no memory leak visible in UART (Zephyr heap stats), device functional after |
| TC-EC-03 | Write empty payload | Write 0-byte payload to Command | ATT error or silent rejection; no crash |
| TC-EC-04 | Power cycle with client connected | Cut PPK2 supply (simulates reset) | Device reboots, re-advertises; counter restarts from 0 |

### 8.5 Acceptance Tests

| Test ID | Scenario | Steps | Pass Criteria |
|---------|----------|-------|---------------|
| AT-01 | Full demo walkthrough | Boot → scan → connect → read counter → send command → disconnect → reconnect | All interactions succeed as in §7.3 |
| AT-02 | PPK2 trace | Capture 30-second trace covering advertising + connected + sleep phases | Trace shows all three distinct phases with annotated current values |
| AT-03 | Code review | Read all source files | Each file has module comment; public functions commented; UUIDs in named constants; no magic numbers |

### 8.6 Traceability Matrix

| Requirement | Priority | Test Case(s) | Status |
|-------------|----------|--------------|--------|
| FR-1.1 | Must | TC-P1-03, TC-P1-04 | Covered |
| FR-1.2 | Must | TC-P1-05 | Covered |
| FR-1.3 | Must | TC-P1-06, TC-P2-08 | Covered |
| FR-1.4 | Should | TC-P3-01 | Covered |
| FR-1.5 | Should | TC-P1-03, TC-P2-09 | Covered |
| FR-2.1 | Must | TC-P1-05 | Covered |
| FR-2.2 | Must | TC-P2-09 | Covered |
| FR-2.3 | Must | TC-P3-01 | Covered |
| FR-2.4 | Should | TC-P3-01 | Covered |
| FR-3.1 | Must | TC-P1-05 | Covered |
| FR-3.2 | Must | TC-P1-05 | Covered |
| FR-3.3 | Must | TC-P2-01 | Covered |
| FR-3.4 | Must | TC-P2-02 | Covered |
| FR-3.5 | Must | TC-P2-02 | Covered |
| FR-3.6 | Should | TC-P2-03 | Covered |
| FR-3.7 | Should | TC-P2-01 | Covered |
| FR-4.1 | Must | TC-P1-05 | Covered |
| FR-4.2 | Must | TC-P2-04, TC-P2-05 | Covered |
| FR-4.3 | Must | TC-P2-06, TC-EC-03 | Covered |
| FR-4.4 | Must | TC-P2-04 | Covered |
| FR-4.5 | Must | TC-P2-04, TC-P2-05 | Covered |
| FR-4.6 | Should | TC-P2-09 | Covered |
| FR-4.7 | May | TC-P2-07 | Covered |
| FR-5.1 | Must | TC-P3-02 | Covered |
| FR-5.2 | Must | TC-P3-02, TC-P3-04 | Covered |
| FR-5.3 | Should | TC-P3-02, TC-P3-03, TC-P3-04, AT-02 | Covered |
| FR-5.4 | Should | TC-P1-01 (code review at build) | Covered |
| FR-6.1 | Must | AT-03 | Covered |
| FR-6.2 | Must | AT-03 | Covered |
| FR-6.3 | Must | AT-03 | Covered |
| FR-6.4 | Should | AT-03 | Covered |
| NFR-1.1 | Must | TC-P1-01 | Covered |
| NFR-1.2 | Must | TC-P2-02 (1 s notify observed) | Covered |
| NFR-1.3 | Must | TC-P2-04 | Covered |
| NFR-2.1 | Should | TC-P3-05 | Covered |
| NFR-2.2 | Should | TC-P3-04 | Covered |
| NFR-3.1 | Should | TC-P3-02 (logging disabled for clean trace) | Covered |
| NFR-4.1 | Must | AT-03 | Covered |
| NFR-4.2 | Should | AT-03 | Covered |

---

## 9. Troubleshooting Guide

| Symptom | Likely Cause | Diagnostic Steps | Corrective Action |
|---------|-------------|-----------------|-------------------|
| Device not visible in nRF Connect scan | Advertising not started; BLE init failed | Check UART log for `Advertising started`; check for error codes in bt_enable callback | Verify `CONFIG_BT=y`, `CONFIG_BT_PERIPHERAL=y` in `prj.conf`; west rebuild |
| nRF Connect shows service but no characteristics | GATT macro misconfigured; UUID mismatch | Enumerate via nRF Connect "expand service"; compare UUIDs to `ble_service.h` constants | Verify `BT_GATT_SERVICE_DEFINE` macro syntax and UUID byte order (128-bit UUIDs in NCS are little-endian byte arrays) |
| Counter characteristic shows wrong value | Endianness error in `sys_put_le32` | Read raw hex bytes from nRF Connect; manually parse as uint32 LE | Use `sys_put_le32(counter, buf)` not manual byte assignment |
| Counter notifications not arriving | CCCD not enabled by client | Check UART log for CCCD change callback | Enable notifications in nRF Connect (bell icon on characteristic); verify `ccc_cfg_changed` callback fires |
| Command write fails with error | Characteristic not writable; max length mismatch | Check ATT error code in nRF Connect | Verify `BT_GATT_CHRC_WRITE` flag and `BT_GATT_PERM_WRITE`; check `max_len` in `BT_GATT_ATTRIBUTE` |
| Response notification not received | CCCD not enabled on Command char; cmd_handler not called | Enable notifications on Command char; add UART log in write callback | Subscribe to Command characteristic notifications before writing |
| Connection interval not updating | Central ignores L2CAP parameter update request | Check nRF Connect "Connection Parameters" tab | iOS enforces minimum 15 ms; document actual value; this is a central limitation |
| PPK2 reads 0 µA | DK still powered from USB, not PPK2 | Check "nRF Power Source" jumper on DK | Move jumper to "External"; verify PPK2 shows supply voltage |
| PPK2 shows ~10 mA flat (no sleep) | PM not configured; JLink USB still connected | Check `CONFIG_PM=y` in build; disconnect JLink USB | Enable `CONFIG_PM=y`, `CONFIG_PM_DEVICE=y`; disconnect JLink before measuring |
| Build error: undefined symbol | NCS version mismatch or missing Kconfig | Read full west output | Run `west update`; check NCS changelog for symbol renames |

---

## 10. Appendix

### 10.1 Kconfig Reference (`prj.conf`)

```kconfig
# BLE
CONFIG_BT=y
CONFIG_BT_PERIPHERAL=y
CONFIG_BT_DEVICE_NAME="nRF54L15-Periph"
CONFIG_BT_DEVICE_APPEARANCE=0
CONFIG_BT_MAX_CONN=1
CONFIG_BT_GATT_CLIENT=n

# Connection parameters
CONFIG_BT_GAP_PERIPHERAL_PREF_MIN_INT=400    # 400 * 1.25 ms = 500 ms
CONFIG_BT_GAP_PERIPHERAL_PREF_MAX_INT=800    # 800 * 1.25 ms = 1000 ms
CONFIG_BT_GAP_PERIPHERAL_PREF_LATENCY=0
CONFIG_BT_GAP_PERIPHERAL_PREF_TIMEOUT=400    # 4 s

# Power management
CONFIG_PM=y
CONFIG_PM_DEVICE=y

# Logging
CONFIG_LOG=y
CONFIG_LOG_DEFAULT_LEVEL=3    # INFO
CONFIG_USE_SEGGER_RTT=n       # Use UART only for power measurement

# Serial (UART logging)
CONFIG_SERIAL=y
CONFIG_UART_CONSOLE=y
CONFIG_CONSOLE=y
```

### 10.2 GATT UUID Constants (Header Excerpt)

```c
/* Custom BLE Peripheral Demo Service UUIDs */
#define BLE_SVC_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE( \
        0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde00))

#define BLE_CHAR_COUNTER_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE( \
        0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde01))

#define BLE_CHAR_COMMAND_UUID \
    BT_UUID_DECLARE_128(BT_UUID_128_ENCODE( \
        0x12345678, 0x1234, 0x5678, 0x1234, 0x56789abcde02))
```

### 10.3 PPK2 Measured Current Values

*(To be filled in during Phase 3 verification — TC-P3-01 through TC-P3-05)*

| Phase | Condition | Peak Current | Average Current | Notes |
|-------|-----------|-------------|-----------------|-------|
| Advertising | 500 ms interval, JLink disconnected | TBD mA | TBD µA | Burst at each advertising event |
| Connected idle | 500 ms interval, no activity, deep sleep | TBD mA | TBD µA | Periodic BLE event wakeups |
| Sleep floor | Between advertising/connection events | — | TBD µA | Deep sleep current |

### 10.4 Workbench Integration

| Resource | Value |
|----------|-------|
| Slot | SLOT3 |
| udev symlink | `/dev/bench_nrf51` |
| RFC2217 serial port | `rfc2217://localhost:4003` |
| J-Link GDB port | `localhost:3335` |
| Flash command | `west flash` or `nrfjprog --program build/zephyr/zephyr.hex --chiperase --verify --reset` |
| GDB command | `arm-none-eabi-gdb build/zephyr/zephyr.elf -ex "target extended-remote localhost:3335"` |

### 10.5 Key Zephyr API Reference

| API | Purpose |
|-----|---------|
| `bt_enable(bt_ready_cb_t)` | Initialise BLE host; callback fires when ready |
| `BT_GATT_SERVICE_DEFINE(name, ...)` | Statically define GATT service at compile time |
| `BT_GATT_CHARACTERISTIC(uuid, props, perms, read_cb, write_cb, user_data)` | Define characteristic |
| `BT_GATT_CCC(ccc_changed_cb, perm)` | Client Characteristic Configuration Descriptor |
| `bt_gatt_notify(conn, attr, data, len)` | Send GATT notification |
| `bt_le_adv_start(param, ad, ad_len, sd, sd_len)` | Start advertising |
| `k_timer_init / k_timer_start` | 1 Hz counter timer |
| `k_work_submit` | Defer notify to system workqueue from timer ISR context |
| `bt_conn_le_param_update(conn, param)` | Request connection parameter update |
