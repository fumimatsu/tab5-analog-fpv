"""Stage the pinned Tab5 drivers only. No app sources or C5 firmware are used."""
from hashlib import sha256
from pathlib import Path
from urllib.request import urlopen
from zipfile import ZipFile

ROOT = Path(__file__).resolve().parents[1]
REF = "5e84cad1e814f9e30f02640fa34bd231d137c747"
SHA256 = "f91344737237c858174ead17b3b09653958f71924305b13ef1862347498dea4f"
CACHE = ROOT / ".local" / "tab5-bsp.zip"
DEST = ROOT / ".deps"
MODULES = {"m5stack_tab5", "esp_lvgl_port", "esp_lcd_st7121"}


def patch_bsp(data: bytes) -> bytes:
    """Keep external supplies low from expander init, before direction changes."""
    text = data.decode().replace("\r\n", "\n")
    def change(before, after):
        nonlocal text
        if text.count(before) != 1:
            raise ValueError("Unexpected Tab5 BSP: " + before)
        text = text.replace(before, after)
    # E1.P2 controls the *other* 5 V rail on M5-Bus. Do not enable it.
    change("write_buf[1] = 0b01100110;", "write_buf[1] = 0b01100010; // EXT5V_EN off")
    change("write_buf[0] = PI4IO_REG_PULL_SEL;\n    write_buf[1] = 0b01111111;",
           "write_buf[0] = PI4IO_REG_PULL_SEL;\n    write_buf[1] = 0b01111011;")
    # E2.P3 is USB-A VBUS. Set the latch *before* enabling the output driver.
    change("write_buf[0] = PI4IO_REG_IO_DIR;\n    write_buf[1] = 0b10111001;",
           """write_buf[0] = PI4IO_REG_OUT_SET;
    write_buf[1] = 0b00000001; // USB5V_EN off
    ESP_ERROR_CHECK(i2c_master_transmit(i2c_dev_handle_pi4ioe2, write_buf, 2, I2C_MASTER_TIMEOUT_MS));
    write_buf[0] = PI4IO_REG_IO_DIR;
    write_buf[1] = 0b10111001;""")
    change("write_buf[0] = PI4IO_REG_PULL_SEL;\n    write_buf[1] = 0b10111001;",
           "write_buf[0] = PI4IO_REG_PULL_SEL;\n    write_buf[1] = 0b10110001;")
    change("write_buf[1] = 0b00001001;", "write_buf[1] = 0b00000001; // keep USB-A off")
    # Preserve FB0 for LVGL. The three landscape buffers are never shared with
    # its tile DMA. Handle both panel initializers in this pinned revision.
    fb = ".num_fbs            = 1,"
    if text.count(fb) != 2:
        raise ValueError("Unexpected DPI frame buffer configuration")
    text = text.replace(fb, ".num_fbs            = 4,")
    change("    /* Add LCD screen */\n    ESP_LOGD(TAG, \"Add LCD screen\");",
           "    extern esp_lcd_panel_handle_t bench_lcd_panel;\n"
           "    bench_lcd_panel = lcd_panels.panel;")
    # The BSP setter returns void and ignores read errors. This checked variant
    # uses the BSP's private I2C handles and verifies both output latches.
    text += r"""
esp_err_t bench_usb_power(bool on)
{
    uint8_t reg = PI4IO_REG_OUT_SET, current, ext;
    esp_err_t err = i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, &reg, 1, &current, 1, 100);
    if (err != ESP_OK) return err;
    uint8_t cmd[2] = {reg, on ? (current | 8) : (current & ~8)};
    err = i2c_master_transmit(i2c_dev_handle_pi4ioe2, cmd, sizeof(cmd), 100);
    if (err != ESP_OK) return err;
    err = i2c_master_transmit_receive(i2c_dev_handle_pi4ioe2, &reg, 1, &current, 1, 100);
    if (err != ESP_OK) return err;
    err = i2c_master_transmit_receive(i2c_dev_handle_pi4ioe1, &reg, 1, &ext, 1, 100);
    if (err != ESP_OK) return err;
    return ((current & 8) == (cmd[1] & 8) && !(ext & 4)) ? ESP_OK : ESP_ERR_INVALID_STATE;
}
"""
    return ("// Tab5 RX bench: external power default off. See tools/prepare_bsp.py\n" + text).encode()


def stage():
    if not CACHE.is_file():
        CACHE.parent.mkdir(exist_ok=True)
        url = f"https://codeload.github.com/fumimatsu/c5-rf-tools/zip/{REF}"
        with urlopen(url, timeout=60) as response:
            data = response.read()
        if sha256(data).hexdigest() != SHA256:
            raise ValueError("Unexpected BSP download")
        CACHE.write_bytes(data)
    if sha256(CACHE.read_bytes()).hexdigest() != SHA256:
        raise ValueError(f"Unexpected BSP archive: {CACHE}")
    with ZipFile(CACHE) as archive:
        prefix = f"c5-rf-tools-{REF}/"
        for entry in archive.infolist():
            if entry.is_dir() or not entry.filename.startswith(prefix):
                continue
            name = entry.filename[len(prefix):]
            if name in ("LICENSE", "NOTICE.md"):
                dest = DEST / name
            elif name.startswith("apps/tab5/components/"):
                rel = Path(name[len("apps/tab5/"):])
                if ".." in rel.parts or rel.parts[1] not in MODULES or rel.parts[2] in ("docs", "examples", "test_apps"):
                    continue
                dest = DEST / rel
            else:
                continue
            data = archive.read(entry)
            if dest.name == "m5stack_tab5.c":
                data = patch_bsp(data)
            if dest.name == "CMakeLists.txt" and dest.parent.name == "esp_lcd_st7121":
                # This vendored driver declares version 1.0.0 in its header.
                # It ships no component manifest for cu_pkg_define_version.
                data = data.split(b"include(package_manager)")[0].rstrip() + b"\n"
            if not dest.exists() or dest.read_bytes() != data:
                dest.parent.mkdir(exist_ok=True, parents=True)
                dest.write_bytes(data)


if __name__ == "__main__":
    stage()
