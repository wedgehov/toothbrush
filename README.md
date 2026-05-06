# Toothbrush Emulator

A two-part hobby / portfolio project: a Zephyr RTOS firmware that emulates a
smart electric toothbrush on the **Nordic nRF5340-DK**, paired with a SwiftUI
companion app for iOS that talks to it over BLE.

```
.
|-- firmware/   Zephyr C firmware (Active Objects, HSM via SMF, BLE peripheral)
|-- ios/        SwiftUI + CoreBluetooth companion app (BLE central)
```

The two halves communicate through a small custom GATT service: the firmware
notifies a packed `[mode, quadrant, elapsed_lo, elapsed_hi]` state payload at
1 Hz, and the phone may write a `uint16` brushing duration (clamped 30..600 s)
to configure how long a session lasts. Mode, quadrant, and power are owned
exclusively by the physical buttons on the dev kit; the phone is an observer
plus a single configurator, never a remote control.

## Subprojects

- **[firmware/](firmware/README.md)** — the embedded C application. Hierarchical
  state machine, debounced GPIO buttons, PWM-driven LED animations, and a BLE
  peripheral exposing the Toothbrush GATT service. Built with `west` against
  the Nordic Connect SDK.
- **[ios/](ios/README.md)** — the SwiftUI companion app. Subscribes to state
  notifications, decodes the live brushing session, and offers a single screen
  to tweak the configured session length.

## Why this exists

The project is structured to demonstrate end-to-end embedded engineering:
firmware patterns that scale (Active Objects, HSMs, decoupled queues), a
real BLE peripheral with a documented GATT profile, and a native mobile
client driving it. Each side stands on its own and is small enough to read in
one sitting.

## Repository layout

This is a monorepo. The firmware history begins in 2026 and was previously a
standalone repository; on the day of the monorepo restructure all firmware
files moved under `firmware/` in a single commit. Use `git log --follow` to
chase any file across that move.
