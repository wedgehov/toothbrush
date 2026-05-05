# Toothbrush Emulator Firmware

A Zephyr RTOS firmware project that emulates a smart electric toothbrush on the
**Nordic nRF5340-DK**. The application uses 4 LEDs to represent the four
quadrants of the mouth, 4 buttons for user interaction, and PWM-driven LED
animations to indicate the current brushing mode.

This project is a hands-on study of professional embedded patterns:
**Active Objects**, **Hierarchical State Machines (HSM)**, **interrupt-driven
debouncing**, and **decoupled event-driven architecture** using Zephyr's
State Machine Framework (SMF), `k_msgq`, and `k_poll`.

> Phase 1: hardware + state machines.
> Phase 2 (this milestone): BLE peripheral with a custom GATT service.
> Phase 3 (next): companion mobile app.

---

## Hardware Mapping

| Function          | nRF5340-DK Resource          | Zephyr alias        |
| ----------------- | ---------------------------- | ------------------- |
| Power button      | `button0`                    | `sw-power`          |
| Mode button       | `button1`                    | `sw-mode`           |
| Next quadrant     | `button2`                    | `sw-quad-next`      |
| Previous quadrant | `button3`                    | `sw-quad-prev`      |
| Quadrant 1 LED    | PWM0 ch0, P0.28 (inverted)   | `pwm-led1`          |
| Quadrant 2 LED    | PWM0 ch1, P0.29 (inverted)   | `pwm-led2`          |
| Quadrant 3 LED    | PWM0 ch2, P0.30 (inverted)   | `pwm-led3`          |
| Quadrant 4 LED    | PWM0 ch3, P0.31 (inverted)   | `pwm-led4`          |

LED brightness is driven by the `pwm0` peripheral with a 20 ms period
(50 Hz refresh) and inverted polarity (the LEDs are active-low on this board).

---

## User-Facing Behavior

- **Power** — Toggles the toothbrush ON / OFF. When turned on, it always
  starts in `CLEAN` mode at quadrant 1.
- **Mode** — Cycles through brushing modes: `CLEAN → WHITE → GUM_CARE → CLEAN`.
- **Next / Prev** — Rotates the active quadrant indicator LED.
- **2-minute timer** — Each brushing session lasts 2 minutes. When time is
  up, all LEDs blink for 3 seconds and the brush turns off.

| Mode       | LED behavior on the active quadrant |
| ---------- | ----------------------------------- |
| `CLEAN`    | Solid on                            |
| `WHITE`    | Fast breathing                      |
| `GUM_CARE` | Slow breathing                      |
| `DONE`     | All 4 LEDs blink at 5 Hz            |
| `OFF`      | All LEDs off                        |

---

## Architecture Overview

The firmware is built around the **Active Object** pattern: independent
modules that communicate exclusively through message queues, never by calling
each other directly. A central router in `main.c` ties them together using
`k_poll`.

```mermaid
flowchart LR
    subgraph HW [Hardware]
        BTN[Buttons GPIO]
        LED[LEDs PWM]
    end

    subgraph ISR [Interrupt Context]
        GPIOISR[GPIO ISR]
        TIMERISR[Debounce k_timer ISR]
    end

    subgraph DEBOUNCE [button_debounce.c]
        DBFSM[Debounce FSM<br/>per button]
    end

    subgraph APP [app_fsm.c]
        APPFSM[Application HSM]
        APPTIMER[Brushing k_timer]
    end

    subgraph LEDMOD [led_anim.c]
        WORK[Workqueue handler<br/>50 Hz tick]
    end

    subgraph BLE [ble_service.c]
        BLEFSM[BLE FSM<br/>ADVERTISING / CONNECTED]
        BLEGATT[GATT Server<br/>State + Command]
    end

    PHONE((Phone)) <-->|BLE radio| BLEGATT
    PHONE <-->|BLE radio| BLEFSM

    BTN --> GPIOISR
    GPIOISR -->|button_event_q| ROUTER
    TIMERISR -->|button_event_q| ROUTER

    ROUTER{{main.c<br/>k_poll router}}

    ROUTER -->|dispatch| DBFSM
    DBFSM -->|button_pressed_q| ROUTER
    ROUTER -->|translate to app event| APPFSM
    APPTIMER -->|app_event_q| ROUTER
    BLEGATT -->|app_event_q| ROUTER
    BLEFSM -->|ble_event_q| ROUTER
    ROUTER -->|dispatch| APPFSM
    ROUTER -->|dispatch| BLEFSM

    APPFSM -->|set_led_anim<br/>led_anim_set_quadrant| WORK
    APPFSM -->|ble_publish_state| BLEGATT
    WORK --> LED
```

### The Four Queues

| Queue                | Producer                                       | Consumer        | Payload                   |
| -------------------- | ---------------------------------------------- | --------------- | ------------------------- |
| `button_event_q`     | GPIO ISRs, debounce `k_timer` ISRs             | Debounce FSMs   | `struct button_event`     |
| `button_pressed_q`   | Debounce FSM (`IDLE` state)                    | `main` router   | `enum button_id`          |
| `app_event_q`        | `main` router, brushing `k_timer`, BLE writes  | App HSM         | `enum app_event_type`     |
| `ble_event_q`        | Zephyr connection callbacks                    | BLE FSM         | `enum ble_event_type`     |

Why three queues instead of one? **Each layer speaks its own vocabulary.**
The debounce layer deals in raw electrical edges. The router translates
*"button N was pressed"* into a semantic application event
(*"power was pressed"*). The application FSM only ever sees clean,
high-level intent. This separation makes each layer independently testable
and replaceable — for example, the BLE module enqueues `app_event_q` events
directly when the phone writes to the Command characteristic, so the
application HSM cannot tell whether a press came from a real button or
from the phone.

### Why `k_poll`?

`main.c` waits on all three queues simultaneously using `k_poll`, which
blocks the thread until *any* of them has data. This is more efficient than
polling each queue with a small `k_msleep`, and keeps latency low. When a
queue signals data is available, the router drains it fully before returning
to sleep.

---

## State Machines

This firmware contains **three** state machines that all run as Active
Objects driven by `main.c`'s `k_poll` router.

### 1. Per-Button Debounce FSM (`button_debounce.c`)

One instance per physical button (4 total). Each instance has its own
`k_timer` and its own `gpio_callback`. The FSM implements an **eager
debounce** — the press is reported the instant the rising edge is seen,
and the FSM then waits for the signal to stabilize before accepting any new
press.

```mermaid
stateDiagram-v2
    [*] --> IDLE
    IDLE --> DEBOUNCING_PRESS : HIGH_EDGE / publish press, start 50ms
    DEBOUNCING_PRESS --> DEBOUNCING_PRESS : HIGH_EDGE or LOW_EDGE / restart 50ms
    DEBOUNCING_PRESS --> PRESSED : TIMEOUT and pin == HIGH
    DEBOUNCING_PRESS --> IDLE : TIMEOUT and pin == LOW (false trigger)
    PRESSED --> DEBOUNCING_RELEASE : LOW_EDGE / start 50ms
    DEBOUNCING_RELEASE --> DEBOUNCING_RELEASE : HIGH_EDGE or LOW_EDGE / restart 50ms
    DEBOUNCING_RELEASE --> IDLE : TIMEOUT and pin == LOW
    DEBOUNCING_RELEASE --> PRESSED : TIMEOUT and pin == HIGH (still held)
```

**Key idea:** the press event is published *immediately* on the leading
edge (zero perceived latency for the user), and the FSM uses the 50 ms
settle window only to filter out subsequent bounces.

### 2. Application HSM (`app_fsm.c`)

A **Hierarchical State Machine**: `CLEAN`, `WHITE`, and `GUM_CARE` are all
children of an `ACTIVE` parent state. Power, quadrant navigation, and the
brushing timer are handled once in the parent; only mode-specific behavior
lives in the children. This is the textbook win for HSMs — no duplicated
event handlers.

```mermaid
stateDiagram-v2
    [*] --> OFF

    OFF --> CLEAN : POWER_PRESSED

    state ACTIVE {
        [*] --> CLEAN
        CLEAN --> WHITE : MODE_PRESSED
        WHITE --> GUM_CARE : MODE_PRESSED
        GUM_CARE --> CLEAN : MODE_PRESSED
    }

    note right of ACTIVE
        Parent ACTIVE handles
        for all child modes:
        - POWER_PRESSED to OFF
        - NEXT/PREV to rotate quadrant
        - TIMER_EXPIRED ticks elapsed_seconds++,
          republishes State, transitions to DONE at 120
        entry: start 1 Hz periodic timer, elapsed=0
        exit:  stop the timer
    end note

    ACTIVE --> OFF : POWER_PRESSED
    ACTIVE --> DONE : elapsed_seconds == 120

    DONE --> OFF : TIMER_EXPIRED (3 s) or POWER_PRESSED
    note right of DONE
        entry: blink all LEDs,
        start 3 s single-shot timer
    end note
```

The brushing session timer is a **single periodic `k_timer`** that ticks at
1 Hz while the FSM is in `ACTIVE`. Each tick increments `elapsed_seconds`
and republishes the State characteristic over BLE so the phone can render
a live progress indicator. When `elapsed_seconds` hits the session length
(120 s) the FSM transitions to `DONE`, which blinks all 4 LEDs for 3
seconds before powering off. Exiting `ACTIVE` (early power-off, or
transition to `DONE`) stops the periodic ticker; `DONE` re-uses the same
`k_timer` as a single-shot 3-second blink timer.

### 3. BLE Connection FSM (`ble_service.c`)

A small two-state FSM that owns the radio's connection lifecycle. Its only
job is to make sure advertising is automatically restarted whenever a
central disconnects.

```mermaid
stateDiagram-v2
    [*] --> ADVERTISING : ble_service_init() / bt_le_adv_start
    ADVERTISING --> CONNECTED : BLE_EVT_CONNECTED
    note right of CONNECTED
        Zephyr stops advertising
        automatically when a peripheral
        connection is established.
    end note
    CONNECTED --> ADVERTISING : BLE_EVT_DISCONNECTED / bt_le_adv_start
```

**Key idea:** the radio re-arming logic lives in `ADVERTISING`'s entry
action, so the *same* code path runs at boot and after every disconnect.
This is the textbook reason to use entry actions in a state machine.

---

## Bluetooth GATT Profile

The toothbrush is exposed as a BLE peripheral named **`Toothbrush`** with
one custom 128-bit service. UUID base:
`a6c5e9f2-7d4b-4a89-ba37-1c5f2ae311XX`.

| Char     | UUID suffix | Properties           | Payload    | Direction        |
| -------- | ----------- | -------------------- | ---------- | ---------------- |
| State    | `…01`       | Read + Notify        | 4 bytes    | Toothbrush → App |
| Command  | `…02`       | Write / Write-no-rsp | 1 byte     | App → Toothbrush |

Each characteristic also carries a Bluetooth-standard
*Characteristic User Description* (CUD, `0x2901`) descriptor so that
generic GATT browsers (nRF Connect, LightBlue, etc.) display them as
"Toothbrush State" and "Toothbrush Command" rather than as raw UUIDs.

**State payload** (4 bytes, little-endian):

| Byte(s) | Field             | Range / values                                         |
| ------- | ----------------- | ------------------------------------------------------ |
| `0`     | mode              | `0=OFF, 1=CLEAN, 2=WHITE, 3=GUM_CARE, 4=DONE`          |
| `1`     | quadrant          | `1..4`                                                 |
| `2..3`  | elapsed_seconds   | `uint16` LE, seconds since the brushing session started; `0` while OFF, pinned to the session length (`120`) while DONE |

Notifications are emitted on every meaningful change:
- mode change (entering OFF / CLEAN / WHITE / GUM_CARE / DONE),
- quadrant rotation (NEXT / PREV),
- once per second while the toothbrush is in `ACTIVE`, so the phone can
  drive a live progress indicator without polling.

**Command payload** is a single byte that maps 1:1 to the physical buttons
and is fed into `app_event_q`, so the application HSM cannot tell whether
a press came from hardware or from the phone:

| Byte | Effect                  |
| ---- | ----------------------- |
| `0x01` | POWER (toggle ON/OFF) |
| `0x02` | MODE (cycle modes)    |
| `0x03` | NEXT quadrant         |
| `0x04` | PREV quadrant         |

---

## Module Layout

```
src/
├── main.c              # k_poll router, queue definitions, init
├── button_debounce.[ch]# 4x debounce FSM, GPIO + timer ISRs
├── app_fsm.[ch]        # Application HSM, brushing timer
├── led_anim.[ch]       # PWM LED animations on a workqueue
└── ble_service.[ch]    # GATT service, advertising, command/state bridge
```

Modules are intentionally decoupled:

- `button_debounce` knows nothing about the application — it just publishes
  *"button X was pressed"*.
- `app_fsm` knows nothing about hardware — it consumes app events and calls
  into `led_anim` and `ble_service`.
- `led_anim` is a pure active object: only its own workqueue handler reads
  or writes animation state; everything else goes through an internal
  command queue.
- `ble_service` runs its own small FSM (ADVERTISING / CONNECTED) that
  re-arms the radio after every disconnect. It also translates GATT writes
  into events on `app_event_q` and forwards application state changes via
  `bt_gatt_notify`. It does not share any data structures with the rest of
  the firmware.
- `main.c` is the only file that knows about all the others.

### Concurrency Notes

- **`led_anim` has zero shared state.** The animation variables are
  exclusively owned by the workqueue handler. Public functions enqueue
  commands into a private message queue and wake the handler, so no locks
  are needed. (Earlier revisions used a `k_spinlock`; the active-object
  refactor removed it entirely.)
- **ISR-safe overflow accounting.** Because `CONFIG_LOG_MODE_IMMEDIATE=y`,
  calling `LOG_*` from an ISR can block on the log backend. Drops from
  `enqueue_button_event` (ISR context) increment an `atomic_t` counter
  instead, exposed via `button_debounce_get_dropped_events()`.
- **BLE thread context.** GATT write callbacks run on the BT RX thread, so
  the command-write handler enqueues the translated event with `K_NO_WAIT`
  and returns immediately. `bt_gatt_notify` is also non-blocking — the
  controller buffers the notification in its own TX queue.

---

## Build & Flash

This project targets `nrf5340dk/nrf5340/cpuapp/ns` and is built with the
**nRF Connect SDK** (Zephyr). From the **nRF Connect for VS Code**
extension, build and flash the `toothbrush_firmware` application
configuration.

### Key Kconfig options (`prj.conf`)

| Option                          | Why                                                |
| ------------------------------- | -------------------------------------------------- |
| `CONFIG_GPIO=y`                 | Buttons                                            |
| `CONFIG_PWM=y`                  | LEDs                                               |
| `CONFIG_POLL=y`                 | `k_poll` in the router                             |
| `CONFIG_SMF=y`                  | State Machine Framework                            |
| `CONFIG_SMF_ANCESTOR_SUPPORT=y` | Hierarchical states for the application FSM       |
| `CONFIG_BT=y`                   | Bluetooth Low Energy                               |
| `CONFIG_BT_PERIPHERAL=y`        | Peripheral role (advertise + accept connections)   |
| `CONFIG_BT_DEVICE_NAME`         | Advertised device name                             |
| `CONFIG_BT_MAX_CONN=1`          | Single concurrent central                          |
| `CONFIG_LOG=y`                  | Logging                                            |
| `CONFIG_LOG_MODE_IMMEDIATE=y`   | Synchronous log output (drives ISR-safety design)  |

> Note: with NCS sysbuild, enabling `CONFIG_BT=y` automatically builds and
> flashes the `ipc_radio` image to the nRF5340 network core, which runs the
> Bluetooth controller. No manual sysbuild config is required.

### Devicetree overlay (`app.overlay`)

Defines the four button aliases and three additional `pwm_ledN` nodes
(only `pwm_led0` exists in the base nRF5340-DK devicetree), and routes
`pwm0` to pins P0.28 – P0.31 with inverted polarity.

---

## What's Next

- **Phase 3 — Companion mobile app.** Drive and observe the toothbrush from
  a phone (e.g. native Swift / SwiftUI on iOS using CoreBluetooth) by
  subscribing to the State characteristic and writing to the Command
  characteristic. The on-device firmware should not need any further
  changes.
- **Optional polish.** Pairing/bonding, OTA DFU via MCUmgr, and persisting
  the last-used mode across power cycles.
