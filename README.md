# wd-an1500-rgb

Control the RGB strip on a **WD_BLACK AN1500** NVMe add-in card from Linux, without WD_BLACK Dashboard.

Stock OpenRGB and other tools can't see this strip. Its ENE lighting controller is not on any SMBus the host can reach: it sits behind the card's Marvell 88NR2241 NVMe RAID controller. WD's software tunnels ENE register reads and writes through two vendor-specific NVMe admin commands. This repo documents those commands and provides a small Python tool that sends them via the standard Linux NVMe passthrough ioctl, plus an OpenRGB controller in [`openrgb/`](openrgb/).

Tested on one AN1500 (lighting firmware `70 50 16 01 05 05`), Debian 13 / Proxmox VE 9, kernel 6.17.

## Usage

Needs root (or write access to the controller's `/dev/nvmeN` character device) and Python 3.9+. No dependencies.

```sh
sudo ./an1500rgb.py info                       # firmware bytes (read-only)
sudo ./an1500rgb.py dump                       # effect block and the 16 LED colours (read-only)
sudo ./an1500rgb.py set ff0000                 # whole strip red
sudo ./an1500rgb.py set ff0000 00ff00 0000ff   # three bands, stretched across 16 LEDs
sudo ./an1500rgb.py rainbow                    # back to the factory effect
sudo ./an1500rgb.py effect comet ff0000 --speed 1 --reverse
sudo ./an1500rgb.py demo                       # cycle through all 13 effects
sudo ./an1500rgb.py --dry-run set 00ff00       # print the NVMe commands without sending them
```

The card is found automatically by its model string. Use `--dev /dev/nvme1` to choose one explicitly.

As a library:

```python
from an1500rgb import AN1500, MODE_STATIC

d = AN1500()
d.set_colors([(0, 255, 0)] * 16)   # (r, g, b), LED 0 first
d.set_mode(MODE_STATIC)
d.apply()
d.close()
```

Changes don't survive a power cycle. The tool never writes the controller's save-to-flash value, so after a reboot the card returns to its stored effect.

## Safety

The commands go to the same NVMe controller that serves your data. The tool only sends the exact command sequences observed in WD's own software. It never touches namespaces, firmware slots or media. In testing, a ZFS pool on the card stayed healthy throughout, but this is early work and the usual cautions apply:

- Back up anything on the card before you first try it.
- Don't write in a tight loop. Rate-limit updates to a few per minute and send them only when something changes.
- Don't pass the card through to a VM while the host is controlling it.

## Protocol

### Transport

| Field | Value |
|---|---|
| Opcode | `0xC7` side-band write, `0xE2` side-band read (NVMe admin, vendor range) |
| Data buffer | 4096 bytes, payload at offset 0 |
| CDW12 | `(sub_cmd << 24) \| (xfer_type << 16) \| 0x01FD` |
| CDW13 | `0x05C00000` |
| CDW14 | byte count (writes: payload length; block reads: `sub_cmd & 0xF`) |

On Windows the same commands go through `IOCTL_STORAGE_PROTOCOL_COMMAND` (`0x2DD3C0`, `ProtocolTypeNvme`, adapter request, admin command). On Linux they go through `NVME_IOCTL_ADMIN_CMD` (`0xC0484E41`).

### Sub-commands

| sub_cmd | xfer_type | Opcode | Meaning |
|---|---|---|---|
| `0x00` | 0 | `C7` | Set ENE register address. Payload `[hi, lo]` |
| `0x01` | 1 | `C7` | Write 1 byte at the current address |
| `0x02` | 2 | `C7` | Write 2 bytes |
| `0x03` | 3 | `C7` | Block write, up to 15 bytes |
| `0x80` | 1 | `C7` | Prime a read of N bytes. Payload `[N]` |
| `0x81` | 1 | `E2` | Read 1 byte. Result at reply offset 8 |
| `0x8N` | 3 | `E2` | Block read of N bytes. Reply offset 8 = count, data at 9..9+N |

A register write is: set address, then 15-byte blocks, then a 2-byte or 1-byte write for the remainder. A block read is: set address, prime with the total length, then repeated `0x86` reads of 6 bytes.

### Registers

| Register | Size | Meaning |
|---|---|---|
| `0xE438` | 48 | LED colours, 16 LEDs × 3 bytes, stored **R, B, G** |
| `0xE060` | 16 | Effect block: byte 0 direct flag, byte 1 effect, byte 2 speed (0 fastest to 4 slowest), byte 3 direction (0 forward, 1 reverse), byte 15 = `0x01` when written |
| `0xE0A0` | 1 | `0x01` = apply. `0xAA` = save to flash (not used by this tool) |
| `0xB500` | 7 | Firmware info (read with prime 7, then one 6-byte block) |
| `0xE0F2` | 1 | Control byte written by WD's software; purpose unknown |
| `0x0606` | 1 | Watchdog in other ENE parts. A byte read returns NVMe status 0x1 on the tested card |

### Effects

The IDs come from the effect table in ENE's HAL. They are the 13 effects WD_BLACK Dashboard offers, and they follow ENE's usual numbering. Effects marked "colour" use the colour registers; the rest generate their own colours.

| ID | Effect | Uses colour |
|---|---|---|
| 0 | Off | |
| 1 | Static | colour |
| 2 | Breathing | colour |
| 3 | Strobing | colour |
| 4 | Color cycle | |
| 5 | Rainbow (factory default) | |
| 6 | Breathing rainbow | |
| 7 | Comet | colour |
| 8 | Rainbow comet | |
| 9 | Moving flash | colour |
| 10 | Flash and dash | |
| 11 | Wave | |
| 12 | Glowing yo-yo | |
| 13 | Starry night | |

The card accepts and reads back every ID, speed and direction, and all 13 effects have been checked by eye.

LED 0 is the end of the strip farthest from the PCIe bracket. The diffuser blends neighbouring LEDs, so separate segments need a dark LED between them.

### How it was found

The protocol comes from static analysis of the ENE "Azeroth" lighting HAL (`AacHal_x64`) bundled with WD_BLACK Dashboard 5.3.2.4. It was then confirmed on the card by reading back every register written. No WD code is included here.

## Status

- [x] Firmware info, effect and colour reads
- [x] Static colours per LED, factory rainbow restore
- [x] All 13 built-in effects with speed and direction, checked by eye
- [x] OpenRGB controller (Linux, C++), see below
- [ ] Windows support
- [ ] Saving the effect to the card's flash

## OpenRGB controller

[`openrgb/`](openrgb/) holds a Linux controller for OpenRGB using the same passthrough. To build it, copy the five files into `Controllers/WDBlackAN1500Controller/` in an OpenRGB source tree (current master) and build as usual; qmake picks them up automatically.

- Detection: matches `WD_BLACK AN1500` in `/sys/class/nvme/*/model` and checks that the lighting controller answers a firmware query. OpenRGB needs write access to `/dev/nvmeN`.
- Modes: Direct, Off, Breathing, Flashing, Spectrum Cycle, Rainbow, Comet, Chase, Wave, Glowing Yo-Yo and Starry Night, with speed and direction. The rainbow versions of Breathing, Comet and Chase use the random colour option.
- Tested with OpenRGB master on Debian 13 / Proxmox VE 9.1: detected automatically, and `openrgb --device "WD_BLACK AN1500" --mode Comet --color FF00FF` sets the expected effect.

## License

GPL-2.0-or-later, the same as OpenRGB, so the protocol code can move there freely.
