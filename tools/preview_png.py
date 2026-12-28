"""Export the 720x1280 RGB565LE buffers produced by display_layout. No hardware."""
from pathlib import Path
import argparse
import struct
import zlib

ROOT = Path(__file__).resolve().parents[1]
NAMES = ("startup", "simulated-auto", "restarting", "no-usb", "ready",
         "simulated-live", "channels", "simulated-watch", "simulated-hold",
         "waterfall", "waterfall-first", "waterfall-all", "waterfall-hold",
         "waterfall-no-sync", "waterfall-4ch", "licenses")
W, H = 720, 1280


def chunk(tag, data):
    return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data))


def pixel(value):
    r, g, b = value >> 11, (value >> 5) & 63, value & 31
    return bytes(((r << 3) | (r >> 2), (g << 2) | (g >> 4), (b << 3) | (b >> 2)))


def png(raw):
    if len(raw) != W * H * 2:
        raise ValueError("Expected a full 720x1280 RGB565LE frame")
    colors = [pixel(n) for n in range(65536)]
    rows = [b"\x00" + b"".join(colors[v] for v in row)
            for row in struct.iter_unpack(f"<{W}H", raw)]
    header = struct.pack(">IIBBBBB", W, H, 8, 2, 0, 0, 0)
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
            + chunk(b"IDAT", zlib.compress(b"".join(rows), 9)) + chunk(b"IEND", b""))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--directory", type=Path, default=ROOT / "build-host")
    args = parser.parse_args()
    for name in NAMES:
        buf = args.directory / (name + ".rgb565")
        buf.with_suffix(".png").write_bytes(png(buf.read_bytes()))
    print(f"Exported {len(NAMES)} LVGL fixtures to {args.directory}")


if __name__ == "__main__":
    main()
