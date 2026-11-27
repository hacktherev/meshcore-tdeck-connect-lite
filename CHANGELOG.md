# Changelog

## v0.2.2 — crash fix

**Flash `tdeck-connect-lite-merged.bin` at address 0x0.**

### Fixed
- **Crash when sending or receiving a message** (introduced in v0.2.0): the code that creates a new message called itself forever and overflowed memory. Found by running the message code on a PC with memory checking
- **Reconnects are fast with big contact lists**: with a saved list, the T-Deck only asks the node for contacts that changed, so messages aren't stuck behind a one-minute download. Gear tab > Refresh lists does a full reload when you want one

### Behind the scenes
- Automatic tests for the message and emoji code now run on every build

## v0.2.1 — fixes, sleep and lock

**Flash `tdeck-connect-lite-merged.bin` at address 0x0.**

### Fixed
- **Contacts loading for minutes**: big lists timed out halfway and restarted in a loop. Now they load in one go, with a "Loading contacts 120 / 300" counter
- **Contacts appear instantly** after the first time: the list is saved on the T-Deck for each node and refreshed quietly in the background. Later refreshes only fetch what changed
- **Swipe direction** flipped
- Hardening for the disconnect when sending or receiving channel messages (more memory for the UI, bigger Bluetooth receive buffer, safer decryption buffers)

### New
- **Screen timeout** (default 5 min; 1 / 5 / 15 min / Never on the gear tab). Screen turns off; any key or touch wakes it
- **Lock**: hold the trackball 3 seconds to lock or unlock (a ring fills while you hold). Lock screen shows the number of new messages. A quick hold (under 3 s) still opens options
- **Diagnostics**: if the T-Deck restarts on its own or the link drops, it now says why (shown as a message and on the gear tab under "About this T-Deck")

## v0.2.0 — touch, search, replies, emoji

**Flash `tdeck-connect-lite-merged.bin` at address 0x0.**

### New
- **Touch screen**: real tabs across the top (star, Contacts, Channels, Rooms, Repeaters, gear). Tap rows and buttons, hold for options, drag to scroll
- **Slower trackball** by default, with Slow / Normal / Fast setting on the gear tab
- **Search**: just start typing on any list tab (Contacts, Repeaters, Rooms, Favorites, Channels)
- **Reply in channels and rooms**: tap someone's message (or hold > Reply to...) to tag them with @[Name]. Mentions show highlighted
- **Heard repeats**: your channel messages show "heard N repeats" as repeaters pass them on
- **Delivered**: DMs and room posts show "received" with the round-trip time
- **Hop count** on every received message
- **Emoji**: 56 common emoji shown in messages, plus a picker (smiley button next to the message box)
- Red dots on tabs that have unread messages

### Notes
- If taps land in the wrong place, the touch direction needs flipping (one-line fix, just report which way it's off)

## v0.1.0 — first release

**Flash `tdeck-connect-lite-merged.bin` at address 0x0** (erase flash first).
Your node needs MeshCore **Companion Bluetooth** firmware, and the phone app must be disconnected from it.

### What it does
- T-Deck connects over Bluetooth to a separate MeshCore companion node (like the phone app). The T-Deck's own LoRa radio is put to sleep
- "Choose your node" screen: scans for nearby MeshCore nodes with signal bars
- PIN pairing (default 123456), remembers the node and reconnects automatically
- Six tabs: Favorites, Contacts, Channels, Rooms, Repeaters, Node
- Chat with contacts, channels (Public, etc.) and rooms, with sending / sent / delivered status
- Rooms log in automatically; set a password with hold-click if needed
- Repeater **Ping**: login + status shows reply time, battery, uptime, SNR
- Favorites (stored on the node, same as the phone app), remove contact, reset route
- Node tab: add newly heard nodes, send advert (nearby / whole mesh), refresh, switch node
- Unread badges, on-screen hints for every control

### Known limits
- Not yet tested on hardware: screen rotation/colors and trackball sensitivity may need tuning
- Messages are kept in memory only (lost on T-Deck reboot)
