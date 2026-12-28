"""Opt-in Tab5 updater for esptool 4.10. List, check and verify do not write flash."""
import argparse
from datetime import datetime
import hashlib
import io
import json
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "build"
TABLE = 0x8000
APP = 0x10000
SIZE = 16 * 1024 * 1024
# (address, reserved sector span, relative path). Never touch the NVS gap.
PARTS = {
    "boot": (0x2000, 0x6000, "bootloader/bootloader.bin"),
    "table": (TABLE, 0x1000, "partition_table/partition-table.bin"),
    "app": (APP, 0x177000, "tab5_c5rx_test.bin"),
}


def require(condition, message):
    if not condition:
        raise RuntimeError(message)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def images(root=BUILD):
    result = {}
    manifest = root / "sha256.json"
    expected = json.loads(manifest.read_text(encoding="utf-8")) if manifest.exists() else None
    for name, (_, size, path) in PARTS.items():
        data = (root / path).read_bytes()
        require(0 < len(data) <= size, f"Invalid {path} size")
        if expected is not None:
            require(sha(data) == expected[path], f"Checksum mismatch: {path}")
        if name != "table":
            require(data[0] == 0xE9 and int.from_bytes(data[12:14], "little") == 18,
                    f"Not an ESP32-P4 image: {path}")
            require(sha(data[:-32]) == data[-32:].hex(), f"Invalid image digest: {path}")
        else:
            # factory type=0/subtype=0, configured offset and exact maximum length
            factory = b"\xaa\x50\x00\x00" + APP.to_bytes(4, "little") + PARTS["app"][1].to_bytes(4, "little")
            require(any(data[i:i+12] == factory for i in range(0, len(data), 32)), "Unexpected partition table")
        result[name] = data
    return result


def guard(dev):
    require(dev.CHIP_NAME == "ESP32-P4", "Wrong chip. Connect only Tab5 USB-C.")
    require(not dev.secure_download_mode, "Secure download device: stop")
    rev = dev.get_chip_revision()
    require(1 <= rev <= 199, f"Incompatible P4 revision {rev // 100}.{rev % 100}")
    require(not dev.get_secure_boot_enabled() and not dev.get_flash_encryption_enabled(),
            "Protected device: stop")
    mac = bytes(dev.read_mac()).hex()
    require(len(mac) == 12 and mac != "000000000000", "Unknown MAC")
    print(f"ESP32-P4 rev {rev // 100}.{rev % 100}, MAC ending {mac[-4:]}")
    return mac


LARGE_FACTORY = 5 * 1024 * 1024


def factory_span(live_table, expected):
    """Match the complete IDF table, including MD5 and all non-app entries."""
    if live_table[:len(expected)] == expected:
        return PARTS["app"][1]
    # tab5_analog_probe 0.3.0 uses an otherwise identical, larger factory slot.
    # Recreate only this specific layout. Never infer capacity from free space.
    if len(expected) != 3072 or expected[64:72] != b"\xaa\x50\x00\x00\x00\x00\x01\x00":
        return None
    if expected[96:112] != b"\xeb\xeb" + b"\xff" * 14:
        return None
    alt = bytearray(expected)
    alt[72:76] = LARGE_FACTORY.to_bytes(4, "little")
    alt[112:128] = hashlib.md5(alt[:96]).digest()
    return LARGE_FACTORY if live_table[:len(alt)] == alt else None


def read_region(dev, address, size):
    """Bound each USB stub transfer. Never continue on an incomplete read."""
    data = bytearray()
    while len(data) < size:
        # Bound the outstanding USB transfer to one stub packet on Tab5.
        count = min(4096, size - len(data))
        buf = dev.read_flash(address + len(data), count)
        require(len(buf) == count, f"Incomplete read at 0x{address + len(data):x}")
        data.extend(buf)
    return bytes(data)


def backup(dev, keys, mac, dest, *, factory_size=None):
    path = dest / (datetime.now().strftime("%Y%m%d-%H%M%S-%f") + "-" + mac[-4:])
    path.mkdir(parents=True, exist_ok=False)
    hashes = {}
    for key in keys:
        offset, size, _ = PARTS[key]
        if key == "app" and factory_size is not None:
            require(factory_size in (size, LARGE_FACTORY), "Unrecognized factory size")
            size = factory_size
        print(f"Saving original {key} at 0x{offset:x}, {size} bytes", flush=True)
        buf = read_region(dev, offset, size)
        f = path / (key + ".bin")
        f.write_bytes(buf)
        require(f.read_bytes() == buf, f"Backup verification failed: {key}")
        hashes[key] = sha(buf)
    (path / "backup.json").write_text(json.dumps({"mac": mac, "sha256": hashes}, indent=2), encoding="utf-8")
    print(f"Backup: {path}", flush=True)
    return path


def restore_set(path, mac):
    meta = json.loads((path / "backup.json").read_text(encoding="utf-8"))
    require(meta["mac"] == mac, "This backup belongs to another board")
    require(set(meta["sha256"]) in ({"app"}, set(PARTS)), "Invalid backup parts")
    data = {}
    for key in PARTS:
        if key not in meta["sha256"]:
            continue
        buf = (path / (key + ".bin")).read_bytes()
        sizes = {PARTS[key][1]}
        if key == "app" and set(meta["sha256"]) == {"app"}:
            sizes.add(LARGE_FACTORY)
        require(len(buf) in sizes and sha(buf) == meta["sha256"][key],
                f"Backup is incomplete or damaged: {key}")
        data[key] = buf
    return data


def plan(action, live_table, files, mac, source=None):
    span = factory_span(live_table, files["table"])
    same = span is not None
    print("Partition table:", f"match (factory {span // 1024} KiB)" if same else "DIFFERENT")
    if action == "check":
        if not same:
            print("App-only update is unavailable. See README before initializing this device.")
        return {}
    if action == "restore":
        result = restore_set(source, mac)
        require("table" in result or (same and len(result["app"]) == span),
                "Refuse app restore to another partition layout")
        return result
    if action == "initialize":
        return files
    require(action == "write" and same, "Different partition layout. App-only write refused.")
    return {"app": files["app"]}


def apply(dev, esptool, payload):
    # Use the standard v4 writer with its own chip, revision, size and security
    # checks intact. Keep one connection for identification, backup and verification.
    pairs = []
    for key, buf in payload.items():
        f = io.BytesIO(buf)
        f.name = key + ".bin"
        pairs.append((PARTS[key][0], f))
    opts = argparse.Namespace(
        chip="esp32p4", addr_filename=pairs, force=False, erase_all=False,
        flash_mode="keep", flash_freq="keep", flash_size="keep",
        no_stub=False, compress=True, no_compress=False, encrypt=False,
        encrypt_files=None, ignore_flash_encryption_efuse_setting=False)
    esptool.write_flash(dev, opts)
    verify_regions(dev, payload)


def verify_regions(dev, payload):
    for key, buf in payload.items():
        offset = PARTS[key][0]
        require(read_region(dev, offset, len(buf)) == buf, f"Read-back failed: {key}")
        print(f"Verified {key}: 0x{offset:x}, {len(buf)} bytes")


def verify_app(dev, live_table, files):
    """Read only the bundled app's exact extent on a compatible layout."""
    span = factory_span(live_table, files["table"])
    require(span is not None, "Different partition layout. App verification refused.")
    verify_regions(dev, {"app": files["app"]})


def run(args, esptool):
    files = images()
    rom = esptool.detect_chip(port=args.port, connect_attempts=5)
    dev = rom
    try:
        mac = guard(rom)
        dev = rom.run_stub()
        dev._port.timeout = 5
        dev._port.write_timeout = 5
        require(esptool.detect_flash_size(dev) == "16MB", "Expected a 16 MB Tab5 flash")
        dev.flash_set_parameters(SIZE)
        table = dev.read_flash(TABLE, 4096)
        require(len(table) == 4096, "Could not read partition table")
        if args.action == "verify":
            verify_app(dev, table, files)
            print("App verification complete. Flash unchanged.")
            return
        payload = plan(args.action, table, files, mac, args.backup)
        if not payload:
            print("Check complete. Flash unchanged.")
            return
        span = factory_span(table, files["table"]) if set(payload) == {"app"} else None
        backup(dev, payload, mac, ROOT / "backups", factory_size=span)
        apply(dev, esptool, payload)
        print("Write and read-back complete.")
    finally:
        try:
            if dev.CHIP_NAME == "ESP32-P4":
                dev.hard_reset()
        finally:
            rom._port.close()


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("action", choices=["list", "check", "verify", "write", "initialize", "restore"])
    ap.add_argument("--port")
    ap.add_argument("--backup", type=Path)
    args = ap.parse_args()
    if args.action == "list":
        from serial.tools.list_ports import comports
        for port in sorted(comports()):
            print(port.device, port.description)
        return
    if not args.port or ((args.action == "restore") != bool(args.backup)):
        ap.error("Set --port and supply --backup only for restore")
    import esptool
    require(esptool.__version__.startswith("4.10."), "Use the ESP-IDF 5.4 Python or esptool==4.10.0")
    print("Tab5 resets after this action, including check and verify. "
          "On boot, v0.7.0 and later start AUTO and power USB-A for the C5.", flush=True)
    run(args, esptool)


if __name__ == "__main__":
    try:
        main()
    except Exception as exc:
        print(f"STOP: {exc}", file=sys.stderr)
        sys.exit(1)
