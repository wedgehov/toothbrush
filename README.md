# Toothbrush Emulator Firmware

A Zephyr RTOS firmware project that emulates a smart electric toothbrush on the
**Nordic nRF5340-DK**. The application uses 4 LEDs to represent the four
quadrants of the mouth, 4 buttons for user interaction, and PWM-driven LED
animations to indicate the current brushing mode.

This project is a hands-on study of professional embedded patterns:
**Active Objects**, **Hierarchical State Machines (HSM)**, **interrupt-driven
debouncing**, and **decoupled event-driven architecture** using Zephyr's
State Machine Framework (SMF), `k_msgq`, and `k_poll`.

> Phase 1 (this milestone): hardware + state machines, no Bluetooth yet.
> Phase 2 (next): expose the toothbrush as a BLE peripheral.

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

    BTN --> GPIOISR
    GPIOISR -->|button_event_q| ROUTER
    TIMERISR -->|button_event_q| ROUTER

    ROUTER{{main.c<br/>k_poll router}}

    ROUTER -->|dispatch| DBFSM
    DBFSM -->|button_pressed_q| ROUTER
    ROUTER -->|translate to app event| APPFSM
    APPTIMER -->|app_event_q| ROUTER
    ROUTER -->|dispatch| APPFSM

    APPFSM -->|set_led_anim<br/>led_anim_set_quadrant| WORK
    WORK --> LED
```

### The Three Queues

| Queue                | Producer                              | Consumer        | Payload                   |
| -------------------- | ------------------------------------- | --------------- | ------------------------- |
| `button_event_q`     | GPIO ISRs, debounce `k_timer` ISRs    | Debounce FSMs   | `struct button_event`     |
| `button_pressed_q`   | Debounce FSM (`IDLE` state)           | `main` router   | `enum button_id`          |
| `app_event_q`        | `main` router, brushing `k_timer`     | App HSM         | `enum app_event_type`     |

Why three queues instead of one? **Each layer speaks its own vocabulary.**
The debounce layer deals in raw electrical edges. The router translates
*"button N was pressed"* into a semantic application event
(*"power was pressed"*). The application FSM only ever sees clean,
high-level intent. This separation makes each layer independently testable
and replaceable — when we add BLE, the BLE module can simply enqueue events
directly into `app_event_q` without knowing anything about buttons.

### Why `k_poll`?

`main.c` waits on all three queues simultaneously using `k_poll`, which
blocks the thread until *any* of them has data. This is more efficient than
polling each queue with a small `k_msleep`, and keeps latency low. When a
queue signals data is available, the router drains it fully before returning
to sleep.

---

## State Machines

This firmware contains **two** state machines that run as Active Objects.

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
        - TIMER_EXPIRED to DONE
        entry: start 2 min timer
        exit:  stop 2 min timer
    end note

    ACTIVE --> OFF : POWER_PRESSED
    ACTIVE --> DONE : TIMER_EXPIRED (2 min)

    DONE --> OFF : TIMER_EXPIRED (3 s) or POWER_PRESSED
    note right of DONE
        entry: blink all LEDs,
        start 3 s timer
    end note
```

The 2-minute timer is started on entry to `ACTIVE` and stopped on exit, so
it's automatically cancelled if the user turns the brush off early. When it
fires, the FSM transitions to `DONE`, which blinks all 4 LEDs for 3 seconds
before powering off.

---

## Module Layout

```
src/
├── main.c              # k_poll router, queue definitions, init
├── button_debounce.[ch]# 4x debounce FSM, GPIO + timer ISRs
├── app_fsm.[ch]        # Application HSM, brushing timer
└── led_anim.[ch]       # PWM LED animations on a workqueue
```

Modules are intentionally decoupled:

- `button_debounce` knows nothing about the application — it just publishes
  *"button X was pressed"*.
- `app_fsm` knows nothing about hardware — it just consumes app events and
  calls into `led_anim`.
- `led_anim` knows nothing about the rest — it just renders animations.
- `main.c` is the only file that knows about all three.

### Concurrency Notes

- **`led_anim` shared state is protected by a `k_spinlock`.** The animation
  variables (`current_anim`, `fade_step`, `active_quadrant`, etc.) are
  written by the app thread and read by the system workqueue thread. The
  spinlock is held only long enough to snapshot the variables into local
  copies — the slow PWM hardware writes happen *outside* the lock.
- **ISR-safe overflow accounting.** Because `CONFIG_LOG_MODE_IMMEDIATE=y`,
  calling `LOG_*` from an ISR can block on the log backend. Drops from
  `enqueue_button_event` (ISR context) increment an `atomic_t` counter
  instead, exposed via `button_debounce_get_dropped_events()`.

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
| `CONFIG_LOG=y`                  | Logging                                            |
| `CONFIG_LOG_MODE_IMMEDIATE=y`   | Synchronous log output (drives ISR-safety design)  |

### Devicetree overlay (`app.overlay`)

Defines the four button aliases and three additional `pwm_ledN` nodes
(only `pwm_led0` exists in the base nRF5340-DK devicetree), and routes
`pwm0` to pins P0.28 – P0.31 with inverted polarity.

---

## What's Next

- **Phase 2 — BLE peripheral.** Expose toothbrush state and accept commands
  over GATT. The application FSM does not need to change — BLE will be just
  another producer for `app_event_q`.
- **Phase 3 — Companion mobile app.** Drive and observe the toothbrush from
  a phone, optionally backed by an AI service.
