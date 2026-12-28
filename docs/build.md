# Build, test and install

[Home](../README.md) · [Wiring](hardware.md) · [日本語の手順](../README.ja.md) · [WATCH4 日本語](../c5/README.md)

Use the **source archive** or a checkout for builds. The **Tab5 firmware archive** contains the prebuilt P4 images, updater, documentation and notices. A separate C5 build is needed for AUTO. Keep the boards physically disconnected from each other when programming either one.

## Build the Tab5 app

Activate ESP-IDF **5.4.2** for ESP32-P4 in a clean shell. Run the following command from the source root.

```sh
idf.py build
```

The project selects ESP32-P4. The target build assembles `main/video_pie.S` for the P4 vector instructions. The host tests exercise the portable implementation. The build downloads a pinned driver archive, checks its SHA-256 and stages three board components. It also uses the dependencies in `dependencies.lock`. Keep the generated `build/` tree in place for testing. Do not use a generic full-device flash command.

The build uses a private copy of the ESP-IDF 5.4.2 DPI driver. `tools/prepare_dpi.py` checks the original source after normalizing line endings and generates `build/tab5_dpi/esp_lcd_panel_dpi.c`. The generated translation unit recognizes four LCD buffers. FB0 stays in portrait while FB1–3 rotate in landscape. The installed SDK stays unchanged. A source mismatch stops this build before flashing.

## Test without a board

The display test needs the managed LVGL component from the build. The reference check downloads files verified by SHA-256 into `.local/ref`. The older receiver UI and its boot image are only used in this optional host test.

```sh
python tools/prepare_reference.py
cmake -S test -B build-host -DCHECK_SCREEN=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build-host --config Release --parallel 4
ctest --test-dir build-host -C Release --output-on-failure
python tools/preview_png.py
python test/test_video_rate.py
```

Use a separate Python environment with **esptool 4.10.0** for `python test/test_flash.py` and the updater below. The test needs the Tab5 build images and simulates the device in memory. It does not access a serial port. Other esptool versions can have incompatible writer interfaces. The reference suite has six C tests, seven updater tests and five rate tests.

## Install the Tab5 app

Use Python 3.11 or 3.12 with `python -m pip install esptool==4.10.0` in an isolated environment. The commands below use that Python. On Windows, `flash.ps1` is an optional front end. Supply `-Python` to choose the interpreter.

1. Save a full backup of the device before starting. Disconnect the C5 and any other boards. The updater only targets compatible 16 MB Tab5 boards with ESP32-P4 rev 0.1–1.99. It rejects protected devices and incompatible chip revisions. It cannot verify the board model from the chip type alone.
2. From the extracted firmware directory or the built project, run `python tools/flash.py list`. Substitute the actual Tab5 USB-C port for COM7 (on macOS, use the appropriate `/dev/cu.usbmodem…` path). Run `python tools/flash.py check --port COM7`. Check and verify reset the Tab5 at the end. Firmware v0.7.0 and later power USB-A on boot.
3. If the partition layout matches, `python tools/flash.py write --port COM7` saves the current factory partition, updates the app at 0x10000, and verifies it by readback. The supported factory sizes are 1,500 KiB and the earlier 5 MiB layout. **Stop if the check reports DIFFERENT.** A separate initialize operation replaces bootloader and partition data and can make other stored data inaccessible. It is not a routine update.
4. Keep the `backups/` directory private. The saved files cover only the regions touched. For a matching device, `python tools/flash.py restore --port COM7 --backup PATH` restores that backup. If verification was interrupted, reconnect and use `python tools/flash.py verify --port COM7` before considering another write.
5. Start the Tab5 alone. Tap **STOP** and confirm **USB-A OFF**. Physically disconnect all power before attaching the [harness](hardware.md).

### If the partition table differs

The matching-layout update was exercised on the test device. A different factory installation can give `Partition table: DIFFERENT` followed by `Check complete`. Only `Partition table: match` qualifies for the normal write. Stop here if you want to preserve the existing layout.

For a deliberate migration, first make and verify a separate full 16 MB backup and make sure you have a way to restore it on the same board. With the C5 disconnected, `python tools/flash.py initialize --port COM7` replaces the bootloader, partition table and application. It can make existing data inaccessible. Its automatic backup covers only those three regions. Migration was tested in a memory model. This release was installed on real hardware by updating the application only.

## Build WATCH4 for the XIAO

This optional extension targets standard 8 MiB XIAO ESP32-C5 hardware and upstream C5VRX-5 **5.0.633**. Start a separate shell using ESP-IDF **6.0.2**. Run these commands from the project root.

```sh
git clone --depth 1 --branch c5vrx5-v5.0.633 https://github.com/Twotoz/C5VRX.git .local/upstream
python c5/prepare.py .local/upstream .local/watch
cd .local/watch
idf.py build
```

The preparation tool checks the upstream commit, stages its sources locally and applies the WATCH4 changes. The generated tree is disposable. Its startup screen reads `WATCH4 UNOFFICIAL` and preserves the calibration notice. The C5 build must use the pinned PHY library. If the build reports an unverified PHY, check the IDF checkout and submodules.

Follow [upstream setup](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4) and the [receiver notes](../c5/README.md). Only use the app-only upgrade on a verified matching stock installation with factory at 0x10000, size 0x300000, followed by flightlog. Save and verify a full backup first. With the receiver isolated, use its own upstream flash tool. The Tab5 updater cannot program the C5. The upstream app-only procedure does not check the partition layout or create the backup for you.

After reboot, confirm `5.0.633-watch.3`, `watch4=1` and an enabled D10 clock using the C5 console command `T`. Stop and remove power before connecting the boards. No receiver binary, boot artwork or physical-device backup belongs in the release archives.

## Check the receiver before wiring

Keep the harness disconnected. Connect only the XIAO to the computer. If it still runs a different project, first follow the [upstream installation guide for 5.0.633](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4#flashing). An app-only WATCH4 update assumes the matching stock installation described above.

1. Open the C5 serial console at 115200 baud, wait for startup and send uppercase `T` without pressing Enter. Check the firmware version. AUTO and WATERFALL require both `5.0.633-watch.3` and `watch4=1`. Stock 5.0.633 can use the saved channel via LIVE.
2. If `requested=0`, use the receiver's [EXPERIMENTAL → Clock Pin D10](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4#optional-digital-video-capture-clock-pin-d10) menu. Turn it on. The receiver menu is separate from the Tab5 settings. If `requested=1` and `enabled=0`, the change is already pending. Power-cycle the XIAO.
3. Send `T` again. Confirm the line below before disconnecting the XIAO and [wiring the boards](hardware.md). Stop if the clock or data pin differs. A successful firmware build alone does not enable the clock.

```text
SAMPLE_CLOCK enabled=1 requested=1 gpio=10 hz=40000000 dac_bit2_gpio=7 reboot=0
```

## Prepare local distribution files

After the Tab5 build and display tests, run `python tools/preview_png.py` and `python tools/package.py`. The output directory is `dist/`. Keep both archives and their checksums together. Use `SHA256SUMS` to check the actual archives. The checksums in the bench notes identify earlier test builds. Fresh ESP-IDF builds may have different build metadata. The package command runs locally, without contacting a board or publishing a release.
