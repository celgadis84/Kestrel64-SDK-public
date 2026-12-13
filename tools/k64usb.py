#!/usr/bin/env python3
"""k64usb — print what a kestrel64-sdk ROM sends over a flashcart USB link.

  python tools/k64usb.py COM5            # SummerCart64 / 64drive virtual serial port (needs pyserial)
  python tools/k64usb.py --file cap.bin  # decode a raw capture instead (also used for tests)

Frames are 'K' '6' '4' type(u8) len(u32 BE) data (see include/k64/usb.h). The cart's own
wrapper bytes around them are skipped by scanning for the magic. Text frames (type 1) are
printed; other types are shown as hex with --all. Input from the PC is not implemented
(printing only).
"""
import argparse
import struct
import sys

MAGIC = b"K64"


def frames(buf):
    """Yield (type, data, consumed) for each complete frame in buf; consumed = bytes to drop."""
    pos = 0
    while True:
        i = buf.find(MAGIC, pos)
        if i < 0 or len(buf) - i < 8:
            return
        typ = buf[i + 3]
        (n,) = struct.unpack(">I", buf[i + 4:i + 8])
        if n > 0x10000:               # not a real header, keep scanning
            pos = i + 1
            continue
        if len(buf) < i + 8 + n:
            return
        yield typ, bytes(buf[i + 8:i + 8 + n]), i + 8 + n
        pos = i + 8 + n


def show(typ, data, all_types):
    if typ == 1:
        sys.stdout.write(data.decode("latin-1"))
        sys.stdout.flush()
    elif all_types:
        print("[type %d, %d bytes] %s" % (typ, len(data), data.hex(" ")))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("port", nargs="?", help="serial port (COMx or /dev/ttyUSBx)")
    ap.add_argument("--file", help="decode a raw capture file")
    ap.add_argument("--all", action="store_true", help="also show non-text frames as hex")
    a = ap.parse_args()
    buf = bytearray()
    if a.file:
        buf += open(a.file, "rb").read()
        for typ, data, used in frames(buf):
            show(typ, data, a.all)
        return 0
    if not a.port:
        ap.error("give a serial port or --file")
    try:
        import serial
    except ImportError:
        sys.exit("pyserial missing: pip install pyserial")
    with serial.Serial(a.port, 115200, timeout=0.2) as s:
        while True:
            buf += s.read(4096)
            last = 0
            for typ, data, used in frames(buf):
                show(typ, data, a.all)
                last = used
            del buf[:last]
            if len(buf) > 1 << 20:
                del buf[:-16]


if __name__ == "__main__":
    sys.exit(main())
