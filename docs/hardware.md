# Wiring and first test

[Home](../README.md) · [Printable diagram in English and Japanese](wiring.pdf) · [日本語](../README.ja.md)

The XIAO sends six parallel digital outputs and a clock to the Tab5. The eight wires below include a common ground. The USB data cable provides power from the Tab5 and carries control messages in both directions. The diagram was drawn for v0.7.0 and the same eight connections apply to v0.9.1.

**Prepare each board separately.** Enable the C5 receiver's **Clock Pin D10** option and power-cycle it. Confirm the Tab5 app starts on its own, tap STOP, then remove USB, external power and both batteries before connecting or changing any wiring. Do not use the old PitScope firmware with this harness.

## Pin map

Use the XIAO component side with USB-C at the top. For the Tab5, look directly at the rear socket and match the [official bottom view](https://m5stack-doc.oss-cn-shenzhen.aliyuncs.com/1145/pinmap_m5bus.svg). A mating connector seen from its wire side can reverse the layout. **M5-Bus numbers are physical contacts.** P4 GPIO numbers are separate.

| Signal | XIAO | C5 GPIO | M5-Bus contact | P4 GPIO | Test code (hex) |
|---|---|---:|---:|---:|---|
| GND | GND | — | 1 | GND | — |
| CLK | D10 | 10 | 2 | 16 | 40 MHz |
| B0 | D4 | 23 | 21 | 2 | 01 |
| B1 | D5 | 24 | 23 | 47 | 02 |
| B2 | D3 | 7 | 19 | 3 | 04 |
| B3 | D7 | 12 | 22 | 48 | 08 |
| B4 | D8 | 8 | 20 | 4 | 10 |
| B5 | D9 | 9 | 8 | 45 | 20 |

- Use short wires and route CLK beside GND. Connect to the digital signals **before** any resistor network. Leave D6, CVBS, 5V, 3V3, HVIN and BAT disconnected. Use 3.3 V logic.
- With USB unplugged, check continuity and test for shorts between adjacent contacts. USB ground can mask a missing ground wire.
- Connect a USB data cable from Tab5 USB-A to XIAO USB-C. This is the only power feed to the XIAO. Power the Tab5 only after completing the checks.
- [Receiver setup](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4#optional-digital-video-capture-clock-pin-d10) moves B2 to D3 when D10 is enabled. The upstream reference suggests sampling on the rising edge. **This prototype samples on the falling edge**, which resolved a one-sample offset on B0 and B1 with the tested harness. Timing margin on other builds is unknown. See `main/receiver.c` in the source archive and [the measurements](../TECHNICAL.md#実機に合わせて変更した点).
- The bus clock is 40 MHz. Each live value appears twice, yielding 20 million distinct sample positions per second. Counting DMA bytes alone cannot establish picture quality.

## Checking the bus

Leave the transmitter off. Tap **STOP**, then briefly tap **TEST**. The screen compares each single-bit value in the table, all high (3F), and all low (00). A successful 8/8 check starts a 60-second stream test. Allow about 72 seconds total. A long press on TEST instead opens the raster viewer.

| Result | Interpretation |
|---|---|
| PASS | Wiring, streaming and exact test-image comparison all passed. |
| RX OK / DAC DIFF | Wiring and continuous capture passed. The strict image comparison failed. This occurred on the tested unit. Record all three results separately. |
| STOPPED | Interrupted before completion. |
| DATA WIRING | A fixed code failed. Isolate both boards from power before rechecking the pin order. |

With stock receiver firmware, use **STOP → LIVE** to view its saved channel. AUTO and four-slot monitoring require the [WATCH4 extension](build.md#build-watch4-for-the-xiao). If live video has no sync, verify the actual transmitter frequency and receiver selection, then check D10 configuration and wiring. A 40 MHz clock does not guarantee a valid video signal.

References: [Tab5 pinout](https://docs.m5stack.com/en/core/Tab5) · [XIAO ESP32-C5 pinout](https://wiki.seeedstudio.com/xiao_esp32c5_getting_started/#pin-map) · Firmware pin map in `main/pins.h`.
