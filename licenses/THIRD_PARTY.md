# Third-party material

The firmware uses ESP-IDF v5.4.2, Espressif components as pinned in dependencies.lock and the Tab5 drivers from M5Stack M5Tab5-UserDemo (fe8aa051beb9385468f7e46b909e764169df3f7a), as vendored in fumimatsu/c5-rf-tools (5e84cad1e814f9e30f02640fa34bd231d137c747). The M5Stack and Espressif drivers retain their upstream notices. See Apache-2.0.txt and CC0-1.0.txt for the respective licences. Upstream source headers and notices are preserved by the staging tool. The test app changes the initial power state and adds register verification. It removes redundant automatic version generation from the vendored ST7121 build file.

- https://github.com/espressif/esp-idf/tree/v5.4.2
- [Additional embedded runtime notices](ESP-IDF-NOTICES.txt) cover the FreeRTOS kernel (MIT), Matthew Conte's TLSF allocator (BSD-3-Clause) and the ESP-IDF sanitizer runtime derived from Linaro code. See the [ESP-IDF v5.4.2 license guide](https://docs.espressif.com/projects/esp-idf/en/v5.4.2/esp32p4/COPYRIGHT.html).
- The ESP32-P4 toolchain is Espressif riscv32-esp-elf 14.2.0_20241119. See its [Newlib notices](COPYING.NEWLIB) and [GCC Runtime Library Exception](COPYING.RUNTIME). The latter accompanies GPLv3 for runtime files that carry the exception. These files describe the toolchain's components, including optional components.
- Espressif DPI panel driver, copyright 2023–2025 Espressif Systems (Shanghai) CO LTD, Apache-2.0. MAD FPV Monitor modifies the framebuffer count and page selection in a local build copy of [esp_lcd_panel_dpi.c](https://github.com/espressif/esp-idf/blob/v5.4.2/components/esp_lcd/dsi/esp_lcd_panel_dpi.c). The source package includes the generator in `tools/prepare_dpi.py`.
- https://github.com/m5stack/M5Tab5-UserDemo/tree/fe8aa051beb9385468f7e46b909e764169df3f7a
- https://github.com/fumimatsu/c5-rf-tools/tree/5e84cad1e814f9e30f02640fa34bd231d137c747/apps/tab5/components
- LVGL v9.2.2 and LVGL-derived material in the port, copyright LVGL Kft, MIT. See LVGL-MIT.txt.
- Noto Sans JP, copyright 2014–2021 Adobe, with Reserved Font Name 'Source'. Weight 500, Japanese and basic Latin subset generated with FontTools and lv_font_conv. See OFL.txt.
- LVGL built-in fonts include Montserrat, copyright 2011 The Montserrat Project Authors (https://github.com/JulietaUla/Montserrat), and Font Awesome Free font glyphs by Fonticons, Inc. (https://fontawesome.com/license/free). Font material is distributed under the SIL Open Font License 1.1 as reproduced in OFL.txt.

The source archive includes an optional WATCH4 extension for [C5VRX by Twotoz and the C5VRX contributors](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4). The files `c5/watch_console.inc` and `c5/watch_control.inc` carry the GPL-3.0-only identifier. See `C5VRX-GPL-3.0.txt` and [the build instructions](../c5/README.md). The upstream C5 firmware, compiled C5 image and optional host-test reference sources are obtained separately.

The Tab5 binary runs on the ESP32-P4. The original RF application of c5-rf-tools is not part of the Tab5 firmware.

## Release scope

The project's original code, including the WATCH4 additions and shared wire format, is distributed under GPL-3.0-only. See [LICENSE](../LICENSE). Changes dated 2026-12-28 add host-controlled four-channel sweeps, temporary tuning, a USB command parser and status reporting to the pinned upstream C5 source at build time. The build preserves the original notices. See [C5 changes](../c5/README.md).

C5VRX is identified here to describe compatibility and acknowledge the original authors. This is an independent project. The [upstream branding policy](https://github.com/Twotoz/C5VRX/blob/ba945b0e516c99e62250d20e41807caa6dc30fc4/assets/BRANDING.md) applies separately to names and artwork, including the boot logo. Neither the C5 firmware image nor the upstream logo is part of the distributed Tab5 packages. The overlay substitutes a plain WATCH4 UNOFFICIAL boot label in menu_ui.c and updates menu_ui.h. An optional host-only reference test downloads the original UI separately. Review the applicable terms before redistributing such builds.

The interface previews under `docs/images/` are generated locally by the LVGL display test. The signals and color bars use deterministic test data. The [development story](../docs/first-video.ja.md) also includes two original images and a short serial log from the earlier USB prototype. The Tab5 build fetches only the display, touch and board-support components listed above from the pinned driver archive. No FPVGateC5MK protocol or RF client is bundled.
