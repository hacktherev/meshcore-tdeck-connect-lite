# Changelog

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
