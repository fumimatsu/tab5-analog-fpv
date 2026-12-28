"""Use the actual esptool v4 writer against memory. Never opens a serial port."""
import contextlib
import hashlib
import io
from pathlib import Path
import sys
import tempfile
import unittest
import zlib

import esptool
from esptool.targets.esp32p4 import ESP32P4ROM

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import flash


class MemoryP4:
    CHIP_NAME = "ESP32-P4"
    IMAGE_CHIP_ID = 18
    IS_STUB = True
    FLASH_WRITE_SIZE = ESP32P4ROM.STUB_CLASS.FLASH_WRITE_SIZE
    FLASH_SECTOR_SIZE = 4096
    BOOTLOADER_FLASH_OFFSET = 0x2000
    WRITE_FLASH_ATTEMPTS = 1
    secure_download_mode = False
    revision = 103

    def __init__(self):
        self.memory = bytearray(b"\x55" * 0x187000)
        self.writes = []

    def get_chip_revision(self):
        return self.revision

    def get_secure_boot_enabled(self):
        return False

    def get_flash_encryption_enabled(self):
        return False

    def get_security_info(self):
        return {"flash_crypt_cnt": 0}

    def get_encrypted_download_disabled(self):
        return False

    def read_mac(self):
        return bytes.fromhex("010203040506")

    def flash_id(self):
        return 0x1840ef

    def read_flash(self, address, length):
        return bytes(self.memory[address:address + length])

    def flash_defl_begin(self, size, compressed, address):
        self.writes.append(address)
        self.current = address
        self.expected = size
        self.z = zlib.decompressobj()
        return (compressed + self.FLASH_WRITE_SIZE - 1) // self.FLASH_WRITE_SIZE

    def flash_defl_block(self, block, seq, timeout):
        data = self.z.decompress(block)
        self.memory[self.current:self.current+len(data)] = data
        self.current += len(data)
        self.expected -= len(data)

    def flash_defl_finish(self, reboot, timeout):
        assert not reboot and self.z.eof and self.expected == 0

    def flash_md5sum(self, address, length):
        return hashlib.md5(self.read_flash(address, length)).hexdigest()


class UpdateTest(unittest.TestCase):
    def setUp(self):
        self.dev = MemoryP4()
        self.files = flash.images()
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)

    def test_bounded_readback(self):
        reads = []

        def read(offset, size):
            reads.append((offset, size))
            return bytes((len(reads),)) * size

        self.dev.read_flash = read
        buf = flash.read_region(self.dev, 0x10000, 2 * 65536 + 23)
        self.assertEqual(reads, [(0x10000 + i * 4096, 4096) for i in range(32)] + [(0x30000, 23)])
        self.assertEqual(buf, b"".join(bytes([i]) * 4096 for i in range(1, 33)) + b"\x21" * 23)
        self.dev.read_flash = lambda offset, size: b"x" * (size - 1)
        with self.assertRaisesRegex(RuntimeError, "Incomplete read at 0x10000"):
            flash.read_region(self.dev, 0x10000, 65537)
        self.assertEqual(self.dev.writes, [])

    def test_verify_only(self):
        d = self.dev
        table = self.files["table"].ljust(4096, b"\xff")
        image = self.files["app"]
        d.memory[flash.APP:flash.APP + len(image)] = image
        before = d.memory.copy()
        flash.verify_app(d, table, self.files)
        self.assertEqual(before, d.memory)
        with self.assertRaisesRegex(RuntimeError, "Different partition layout"):
            flash.verify_app(d, b"wrong", self.files)
        d.memory[flash.APP + len(image) - 1] ^= 1
        with self.assertRaisesRegex(RuntimeError, "Read-back failed"):
            flash.verify_app(d, table, self.files)
        self.assertEqual(d.writes, [])

    def test_wrong_target(self):
        for rev in (0, 300, 302):
            self.dev.revision = rev
            with self.assertRaises(RuntimeError):
                flash.guard(self.dev)
        self.dev.revision = 103
        self.dev.CHIP_NAME = "ESP32-C5"
        with self.assertRaises(RuntimeError):
            flash.guard(self.dev)
        self.dev.CHIP_NAME = "ESP32-P4"
        self.dev.secure_download_mode = True
        with self.assertRaises(RuntimeError):
            flash.guard(self.dev)
        self.assertEqual(self.dev.writes, [])

    def test_partition_mismatch(self):
        with self.assertRaises(RuntimeError):
            flash.plan("write", b"wrong", self.files, "m")
        self.assertFalse(flash.plan("check", b"wrong", self.files, "m"))
        self.assertEqual(self.dev.writes, [])

    def test_app_update_restore(self):
        d = self.dev
        mac = flash.guard(d)
        d.memory[0x8000:0x8c00] = self.files["table"]
        before = d.memory.copy()
        table = d.read_flash(0x8000, 4096)
        app = flash.plan("write", table, self.files, mac)
        dest = flash.backup(d, app, mac, Path(self.temp.name))
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, app)
        self.assertEqual(d.writes, [0x10000])
        self.assertEqual(d.memory[:0x10000], before[:0x10000])
        self.assertEqual(d.read_flash(0x10000, len(app["app"])), app["app"])
        with self.assertRaises(RuntimeError):
            flash.plan("restore", table, self.files, "unrelated", dest)
        payload = flash.plan("restore", table, self.files, mac, dest)
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, payload)
        self.assertEqual(d.memory, before)
        (dest / "app.bin").write_bytes(b"bad")
        with self.assertRaises(RuntimeError):
            flash.restore_set(dest, mac)

    def test_five_mib_factory(self):
        d = self.dev
        mac = flash.guard(d)
        d.memory.extend(b"\x99" * (0x510000 - len(d.memory)))
        table = bytearray(self.files["table"])
        table[72:76] = (5 * 1024 * 1024).to_bytes(4, "little")
        table[112:128] = bytes.fromhex("88bf7600801ef61fd5ffcd507feb1211")
        d.memory[0x8000:0x8c00] = table
        before = d.memory.copy()
        span = flash.factory_span(table, self.files["table"])
        self.assertEqual(span, 0x500000)
        app = flash.plan("write", table, self.files, mac)
        self.assertEqual(set(app), {"app"})
        dest = flash.backup(d, app, mac, Path(self.temp.name), factory_size=span)
        self.assertEqual((dest / "app.bin").stat().st_size, 0x500000)
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, app)
        self.assertEqual(d.writes, [0x10000])
        self.assertEqual(d.memory[:0x10000], before[:0x10000])
        with self.assertRaises(RuntimeError):
            flash.plan("restore", self.files["table"], self.files, mac, dest)
        restored = flash.plan("restore", table, self.files, mac, dest)
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, restored)
        self.assertEqual(d.memory, before)
        for i in (2, 36, 68, 74, 110, 114, 180):
            changed = bytearray(table)
            changed[i] ^= 1
            with self.assertRaises(RuntimeError):
                flash.plan("write", changed, self.files, mac)

    def test_install(self):
        d = self.dev
        mac = flash.guard(d)
        before = d.memory.copy()
        payload = flash.plan("initialize", b"other", self.files, mac)
        dest = flash.backup(d, payload, mac, Path(self.temp.name))
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, payload)
        self.assertEqual(d.writes, [0x2000, 0x8000, 0x10000])
        self.assertEqual(d.memory[0x9000:0x10000], before[0x9000:0x10000])
        restore = flash.restore_set(dest, mac)
        with contextlib.redirect_stdout(io.StringIO()):
            flash.apply(d, esptool, restore)
        self.assertEqual(d.memory, before)


if __name__ == "__main__":
    unittest.main(verbosity=2)
