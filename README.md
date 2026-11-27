# MeshCore T-Deck Connect Lite

Turn a LilyGo T-Deck into a dead-simple screen and keyboard for a **separate** MeshCore node,
connected over Bluetooth, the same way the phone app connects.

Leave your node (RAK, Heltec, T1000-E, …) running somewhere with good coverage. Pick up the T-Deck,
and it connects to that node so you can read and send messages. The T-Deck's own LoRa radio is not used (it's put to sleep).

## What it does (and nothing more)

| Tab | What's there |
|---|---|
| **Favorites** | Starred contacts, rooms and repeaters |
| **Contacts** | People. Click to chat |
| **Channels** | Public and any other channels on the node |
| **Rooms** | Room servers. Logs in automatically |
| **Repeaters** | Click for **Ping** (alive? battery, uptime, SNR) |
| **Node** | Add newly heard contacts, send an advert, switch node |

Favorites are stored on the node itself, so they match what the phone app shows.

## Controls

| | |
|---|---|
| Tap | Tabs, rows, buttons. Tap a name in a channel to reply to them |
| Hold (finger or click) | Options |
| Drag | Scroll |
| Roll up / down | Move |
| Roll left / right | Switch tab (in a chat: go back) |
| Click | Open / send |
| **Hold** click | Options: favorite, remove, reset route, password |
| Keyboard | Type. On a list, typing searches. **Enter** sends. **Backspace** on an empty message goes back |

## Node setup

Your node needs the **Companion Bluetooth** (BLE) firmware. Turn off the phone's Bluetooth
connection to it first: a node accepts only one app at a time.

First connection asks for the node's PIN. Most nodes without a screen use **123456**;
nodes with a screen show their PIN. The T-Deck remembers the node and reconnects on its own.

## Flashing

Every push builds automatically. Open **Actions → latest run → Artifacts** and download
`tdeck-connect-lite-firmware`.

* `tdeck-connect-lite-merged.bin`: flash at address **0x0** with any ESP web flasher
  (e.g. https://espressif.github.io/esptool-js/), or
  `esptool.py --chip esp32s3 write_flash 0x0 tdeck-connect-lite-merged.bin`
* `tdeck-connect-lite-app.bin`: app only, at 0x10000

To build locally: `pio run -e tdeck -t upload`

If the screen is upside down or colours look inverted, change `TDECK_ROTATION` / `TDECK_INVERT`
in `src/display.h`.

## Not in Lite (on purpose)

Maps, CLI, telemetry, channel editing, radio settings. Those can go in a later advanced version.
Messages are kept in memory only. Anything that arrives while the T-Deck is off waits on the node
and downloads when you reconnect.
