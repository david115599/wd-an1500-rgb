#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
"""Control the RGB strip on a WD_BLACK AN1500 NVMe add-in card from Linux.

The AN1500's lighting is an ENE controller sitting behind the card's Marvell
88NR2241 NVMe controller. WD_BLACK Dashboard reaches it through ENE's
"Azeroth" HAL, which tunnels ENE SMBus-style transactions inside two
vendor-specific NVMe admin commands:

    0xC7  side-band write   (data host -> controller, 4 KiB buffer)
    0xE2  side-band read    (data controller -> host, 4 KiB buffer)

    CDW12 = (sub_cmd << 24) | (xfer_type << 16) | 0x01FD
    CDW13 = 0x05C00000
    CDW14 = byte count (writes: payload length; block reads: sub_cmd & 0xF)

    sub_cmd 0x00, type 0: set ENE register address (payload = [hi, lo])
    sub_cmd 0x01, type 1: write 1 byte at the current address
    sub_cmd 0x02, type 2: write 2 bytes
    sub_cmd 0x03, type 3: write up to 15 bytes (block)
    sub_cmd 0x80, type 1: prime a read of N bytes (payload = [N])
    sub_cmd 0x81, type 1: read 1 byte            -> reply[8]
    sub_cmd 0x8N, type 3: read N-byte block      -> reply[8] = count, reply[9:9+N] = data

Only command sequences observed in the vendor HAL are used. Nothing here
touches namespaces, firmware slots or the NAND.
"""
import argparse
import ctypes
import fcntl
import os
import sys
import time

NVME_IOCTL_ADMIN_CMD = 0xC0484E41  # _IOWR('N', 0x41, struct nvme_passthru_cmd)
OP_SB_WRITE = 0xC7
OP_SB_READ = 0xE2
CDW13 = 0x05C00000
BUF_LEN = 0x1000
TIMEOUT_MS = 30000

REG_COLORS = 0xE438     # 3 bytes per LED; the HAL reads 0x30 bytes = 16 LEDs
REG_EFFECT = 0xE060     # 16-byte effect block, last byte = 1
REG_E0F2 = 0xE0F2       # single-byte control (purpose not yet confirmed)
REG_APPLY = 0xE0A0      # 0x01 = apply; 0xAA = save to the controller's flash (never used here)
REG_WDT = 0x0606
LED_COUNT = 16
MODE_OFF = 0x00
MODE_STATIC = 0x01
MODE_RAINBOW = 0x05     # the card's factory default
# Effect IDs from the ENE Azeroth HAL's effect table (the same 13 that WD_BLACK
# Dashboard offers). True = the effect uses the colour registers.
EFFECTS = {
    "static": (0x01, True),
    "breathing": (0x02, True),
    "strobing": (0x03, True),
    "color-cycle": (0x04, False),
    "rainbow": (0x05, False),
    "breathing-rainbow": (0x06, False),
    "comet": (0x07, True),
    "comet-rainbow": (0x08, False),
    "moving-flash": (0x09, True),
    "flash-and-dash": (0x0A, False),
    "wave": (0x0B, False),
    "glowing-yoyo": (0x0C, False),
    "starry-night": (0x0D, False),
}
SPEED_FASTEST, SPEED_NORMAL, SPEED_SLOWEST = 0x00, 0x02, 0x04
# The chip stores each LED as R, B, G (same as ENE DRAM controllers). LED 0 is the
# end of the strip farthest from the PCIe bracket.


class PassthruCmd(ctypes.Structure):
    _fields_ = [
        ("opcode", ctypes.c_uint8), ("flags", ctypes.c_uint8), ("rsvd1", ctypes.c_uint16),
        ("nsid", ctypes.c_uint32), ("cdw2", ctypes.c_uint32), ("cdw3", ctypes.c_uint32),
        ("metadata", ctypes.c_uint64), ("addr", ctypes.c_uint64),
        ("metadata_len", ctypes.c_uint32), ("data_len", ctypes.c_uint32),
        ("cdw10", ctypes.c_uint32), ("cdw11", ctypes.c_uint32), ("cdw12", ctypes.c_uint32),
        ("cdw13", ctypes.c_uint32), ("cdw14", ctypes.c_uint32), ("cdw15", ctypes.c_uint32),
        ("timeout_ms", ctypes.c_uint32), ("result", ctypes.c_uint32),
    ]


assert ctypes.sizeof(PassthruCmd) == 72


class NvmeError(RuntimeError):
    pass


def find_an1500():
    for name in sorted(os.listdir("/sys/class/nvme")):
        try:
            model = open(f"/sys/class/nvme/{name}/model").read().strip()
        except OSError:
            continue
        if "AN1500" in model:
            return f"/dev/{name}"
    return None


class AN1500:
    def __init__(self, dev=None, dry_run=False, verbose=False):
        self.dev = dev or find_an1500()
        if not self.dev:
            raise NvmeError("no WD_BLACK AN1500 found under /sys/class/nvme")
        self.dry_run, self.verbose = dry_run, verbose
        self.fd = None if dry_run else os.open(self.dev, os.O_RDWR)
        self.buf = ctypes.create_string_buffer(BUF_LEN)

    def close(self):
        if self.fd is not None:
            os.close(self.fd)
            self.fd = None

    def _cmd(self, opcode, sub_cmd, xfer_type, cdw14, payload=b""):
        ctypes.memset(self.buf, 0, BUF_LEN)
        ctypes.memmove(self.buf, payload, len(payload))
        cmd = PassthruCmd(
            opcode=opcode, addr=ctypes.addressof(self.buf), data_len=BUF_LEN,
            cdw12=(sub_cmd << 24) | (xfer_type << 16) | 0x01FD,
            cdw13=CDW13, cdw14=cdw14, timeout_ms=TIMEOUT_MS)
        if self.verbose or self.dry_run:
            print(f"  op={opcode:#04x} cdw12={cmd.cdw12:#010x} cdw13={cmd.cdw13:#010x} "
                  f"cdw14={cdw14} payload={payload.hex()}", file=sys.stderr)
        if self.dry_run:
            return bytes(BUF_LEN)
        status = fcntl.ioctl(self.fd, NVME_IOCTL_ADMIN_CMD, cmd)
        if status:
            raise NvmeError(f"NVMe status {status:#x} for opcode {opcode:#x} cdw12={cmd.cdw12:#x}")
        return self.buf.raw

    # --- ENE side-band primitives -------------------------------------------------
    def _set_address(self, reg):
        self._cmd(OP_SB_WRITE, 0x00, 0, 0, bytes([reg >> 8, reg & 0xFF]))

    def read_byte(self, reg):
        self._set_address(reg)
        return self._cmd(OP_SB_READ, 0x81, 1, 0)[8]

    def read_block(self, reg, length, chunk=6):
        """Prime a read of `length` bytes at `reg`, then pull it in `chunk`-byte blocks."""
        self._set_address(reg)
        self._cmd(OP_SB_WRITE, 0x80, 1, 0, bytes([length]))
        out = b""
        while len(out) < length:
            reply = self._cmd(OP_SB_READ, 0x80 | chunk, 3, chunk)
            out += reply[9:9 + chunk]
        return out[:length]

    def write_regs(self, reg, data):
        """Mirror of the HAL's WriteRegs: set address, then 15-byte blocks / word / byte."""
        data = bytes(data)
        self._set_address(reg)
        while len(data) > 15:
            self._cmd(OP_SB_WRITE, 0x03, 3, 15, data[:15])
            data = data[15:]
        if len(data) > 2:
            self._cmd(OP_SB_WRITE, 0x03, 3, len(data), data)
        elif len(data) == 2:
            self._cmd(OP_SB_WRITE, 0x02, 2, 2, data)
        elif len(data) == 1:
            self._cmd(OP_SB_WRITE, 0x01, 1, 1, data)

    # --- device-level operations --------------------------------------------------
    def firmware_info(self):
        self._set_address(0xB500)
        self._cmd(OP_SB_WRITE, 0x80, 1, 0, b"\x07")
        return self._cmd(OP_SB_READ, 0x86, 3, 6)[9:15]

    def watchdog(self):
        return self.read_byte(REG_WDT)

    def colors(self):
        """Current LED colours as (r, g, b) tuples."""
        raw = self.read_block(REG_COLORS, LED_COUNT * 3)
        return [(raw[i], raw[i + 2], raw[i + 1]) for i in range(0, len(raw), 3)]

    def effect(self):
        return self.read_block(REG_EFFECT, 16)

    def set_colors(self, colors, offset=0):
        """Write (r, g, b) colours starting at LED `offset`. Takes effect on apply()."""
        flat = b"".join(bytes((r, b, g)) for r, g, b in colors)
        self.write_regs(REG_COLORS + offset * 3, flat)

    def set_mode(self, mode, speed=SPEED_NORMAL, reverse=False):
        """Select a built-in effect. Block layout follows ENE's: [0] direct, [1] mode,
        [2] speed (0 fastest .. 4 slowest), [3] direction, [15] = 1."""
        block = bytearray(16)
        block[1], block[2], block[3], block[15] = mode, speed, int(reverse), 1
        self.write_regs(REG_EFFECT, block)

    def apply(self):
        """Latch the written registers. Never writes 0xAA (save to flash)."""
        self.write_regs(REG_APPLY, b"\x01")


def parse_color(s):
    s = s.lstrip("#")
    return bytes.fromhex(s) if len(s) == 6 else None


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--dev", help="NVMe controller char device (default: autodetect)")
    p.add_argument("--dry-run", action="store_true", help="print commands, send nothing")
    p.add_argument("-v", "--verbose", action="store_true")
    sub = p.add_subparsers(dest="action", required=True)
    sub.add_parser("info", help="read firmware info and watchdog byte (read-only)")
    sub.add_parser("dump", help="read colour and effect registers (read-only)")
    rd = sub.add_parser("read", help="read raw bytes at a register")
    rd.add_argument("reg", type=lambda x: int(x, 0))
    rd.add_argument("length", type=int, nargs="?", default=1)
    sc = sub.add_parser("set", help="static mode with per-LED colours (LED 0 first)")
    sc.add_argument("colors", nargs="+", help="RRGGBB values; one value fills the strip, "
                    "fewer than 16 are stretched evenly along it")
    sub.add_parser("rainbow", help="return to the factory rainbow effect")
    ef = sub.add_parser("effect", help="run a built-in effect")
    ef.add_argument("name", choices=list(EFFECTS) + ["off"])
    ef.add_argument("colors", nargs="*", help="RRGGBB values for effects that use colour")
    ef.add_argument("--speed", type=int, choices=range(5), default=SPEED_NORMAL,
                    help="0 fastest .. 4 slowest (default 2)")
    ef.add_argument("--reverse", action="store_true", help="reverse the direction")
    dm = sub.add_parser("demo", help="show each effect in turn")
    dm.add_argument("--seconds", type=float, default=6)
    args = p.parse_args()

    dev = AN1500(args.dev, args.dry_run, args.verbose)
    try:
        if args.action == "info":
            print("device  ", dev.dev)
            print("firmware", dev.firmware_info().hex(" "))
            print("watchdog", f"{dev.watchdog():#04x}")
        elif args.action == "dump":
            print("effect @E060:", dev.effect().hex(" "))
            for i, c in enumerate(dev.colors()):
                print(f"  led {i:2d}: {bytes(c).hex()}")
        elif args.action == "read":
            data = dev.read_block(args.reg, args.length) if args.length > 1 else bytes([dev.read_byte(args.reg)])
            print(data.hex(" "))
        elif args.action == "set":
            cols = [parse_color(c) for c in args.colors]
            if None in cols:
                p.error("colours must be 6 hex digits")
            cols = [tuple(c) for c in cols[:LED_COUNT]]
            cols = [cols[i * len(cols) // LED_COUNT] for i in range(LED_COUNT)]
            dev.set_colors(cols)
            dev.set_mode(MODE_STATIC)
            dev.apply()
        elif args.action == "rainbow":
            dev.set_mode(MODE_RAINBOW)
            dev.apply()
        elif args.action == "effect":
            cols = [parse_color(c) for c in args.colors]
            if None in cols:
                p.error("colours must be 6 hex digits")
            if cols:
                cols = [tuple(c) for c in cols[:LED_COUNT]]
                dev.set_colors([cols[i * len(cols) // LED_COUNT] for i in range(LED_COUNT)])
            mode = MODE_OFF if args.name == "off" else EFFECTS[args.name][0]
            dev.set_mode(mode, args.speed, args.reverse)
            dev.apply()
        elif args.action == "demo":
            dev.set_colors([(255, 0, 0)] * 8 + [(0, 80, 255)] * 8)
            for name, (mode, _) in EFFECTS.items():
                print(f"{mode:2d} {name}", flush=True)
                dev.set_mode(mode)
                dev.apply()
                time.sleep(args.seconds)
    finally:
        dev.close()


if __name__ == "__main__":
    main()
