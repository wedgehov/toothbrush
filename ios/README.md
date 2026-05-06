# Toothbrush iOS Companion App

A SwiftUI app that connects to the Zephyr toothbrush firmware over BLE,
visualizes the live brushing session in real time, and lets the user
configure the session duration.

> Status: not yet scaffolded. The Xcode project will live next to this
> README at `ios/Toothbrush/`.

## One-time setup

The Xcode project needs to be created interactively in Xcode (it bundles a
`.xcodeproj` and a small set of starter Swift files):

1. Open Xcode and pick **File -> New -> Project...**
2. Choose **iOS -> App**.
3. Set:
   - Product Name: `Toothbrush`
   - Interface: `SwiftUI`
   - Language: `Swift`
   - Storage: `None`
4. Save the project into `ios/` (so the result is `ios/Toothbrush/Toothbrush.xcodeproj`).
5. In the target's **Info** tab, add this key (BLE on iOS will not start
   without it and the app will be killed by the OS on first scan):
   - `Privacy - Bluetooth Always Usage Description`
     (`NSBluetoothAlwaysUsageDescription`)
   - Suggested value: *"Used to connect to the Toothbrush dev kit and show
     live brushing state."*

After that, the actual Swift sources (`ToothbrushManager.swift`,
`ContentView.swift`, etc.) are written and edited from Cursor in the normal
way; Xcode is only needed to build and run on a device or the simulator.

## GATT contract

The companion app talks to the firmware through the custom Toothbrush GATT
service. See [`../firmware/README.md`](../firmware/README.md) for the full
service / characteristic layout, UUIDs, and the 4-byte state payload format.
