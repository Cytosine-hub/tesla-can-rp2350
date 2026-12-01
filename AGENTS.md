# Project instructions

- This repository is the RP2350 + ESP32-C3 port. Do not modify the adjacent Auto-KVM project or flash its active devices.
- Read README.md and docs/PORTING.md before extending firmware. Report implemented versus hardware-validated functionality separately.
- Default CAN mode is real silent mode (`gpio_tx = -1`); the physical transceiver TXD remains high. A no-transmit application is not automatically a silent CAN controller.
- Core1 owns all can2040 calls and CAN IRQs. Core0 owns USB/UART, decoding and dashboards. No flash erase/write or blocking web/serial operation on the CAN core.
- Keep commands bounded, CRC-protected and acknowledged. No arbitrary CAN write endpoint. Fixed synthetic test frames require the bench jumper and explicit Bench mode.
- Never claim 0.1 implements the upstream's active EAP/FSD functions. Track each feature in docs/PORTING.md, including known driver limitations.
- Keep vendored files byte-identical. Record the upstream commit and hash in third_party/manifest.json; put adaptations in common/ or firmware/.
- Run `python3 tools/check.py`; cross-compile affected firmware with the scripts in tools/. No hardware flashing is needed for offline changes.
- Keep credentials out of source control. Wi-Fi AP passwords are generated per device and printed only to its local USB console.
- Use branch prefix `codex/` for new development branches.
