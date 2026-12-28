# MAD FPV Monitor

[日本語ガイド](README.ja.md) · [Wiring diagram / 配線図](docs/wiring.pdf) · [Bench measurements](docs/benchmarks.md) · [Build & test](docs/build.md)

Turn an **M5Stack Tab5** and a **Seeed Studio XIAO ESP32-C5** into a portable 5.8 GHz analog FPV monitor. Leave it on the pit table. When a transmitter on a watched channel comes on, the screen switches from four signal traces to its camera feed. Tap the picture for a landscape view.

| Watch four channels | View one feed | Set the four slots |
|:--:|:--:|:--:|
| ![Four signal traces and an E1 candidate](docs/images/simulated-auto.png) | ![Color bars above held signal traces](docs/images/simulated-hold.png) | ![Touch channel picker](docs/images/channels.png) |

*These are renders of the firmware UI with simulated signals, color bars and illustrative counters. The interface uses Japanese and English labels.*

**Ground testing only.** Do not use this experimental receiver to pilot an aircraft. A tap or signal loss can interrupt the picture. Camera-to-screen latency has not been measured.

## What you need

- M5Stack Tab5 with 16 MB flash. Tested on ESP32-P4 revision 1.3. The updater targets revisions 0.1–1.99. Revision 3.x is unsupported.
- XIAO ESP32-C5 with a suitable receive antenna. The WATCH4 build was tested on the standard 8 MiB board.
- USB-A to USB-C **data** cable, a short eight-wire harness and a mating M5-Bus connector. A USB-C data cable for setting up the Tab5.
- Tab5 firmware **v0.8.0** and one of the receiver options below. No PC is needed during normal operation.

| Receiver firmware | Available modes |
|---|---|
| [C5VRX-5 5.0.633](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4) | Saved channel via **STOP → LIVE**, wiring test and test raster |
| [WATCH4 5.0.633-watch.3](docs/build.md#build-watch4-for-the-xiao) | All of the above plus automatic selection at boot, four-channel monitoring and manual pinning |

The Tab5 and the receiver have **different firmware**. The Tab5 archive contains no C5 image. The WATCH4 extension is an independent modification of [C5VRX by Twotoz and the C5VRX contributors](https://github.com/Twotoz/C5VRX).

## First setup

1. **Keep the boards disconnected from each other.** [Build or install the Tab5 app](docs/build.md). On its first boot, tap **STOP** and check for `USB-A OFF`. Set up the C5 separately. Enable **EXPERIMENTAL → Clock Pin D10** on the C5 and power-cycle it.
2. Remove batteries, USB and all external power from both boards. Follow the [eight-wire diagram](docs/wiring.pdf) and [pin table](docs/hardware.md). Check continuity and adjacent pins before connecting USB. Never power this harness with the previous PitScope firmware.
3. Connect the XIAO to the Tab5 USB-A port with the data cable. This cable supplies the C5. Do not add a 5 V or 3.3 V wire. Power the Tab5.
4. With the transmitter off, press **STOP**, then tap **TEST** briefly. Check all eight code patterns and the 60-second stream result. Read [what the result means](docs/hardware.md#checking-the-bus) before using LIVE or AUTO.

## At the pit table

| Action | What happens |
|---|---|
| Boot with WATCH4 or tap **AUTO** | Scan the saved channels. After two qualifying sweeps, try the first candidate in screen order. Resume scanning after signal loss. |
| Tap **4CH MONITOR** | Keep scanning even if video is detected. |
| Tap a channel | Stay on it through signal loss. Tap **AUTO** to release it. |
| Tap **STOP → 局の設定** | Choose a slot, a frequency and **保存** to save. Defaults are E2, E1, F3, F5. |
| Tap live video | Switch from portrait to 960 × 720 landscape with 4:3 proportions. Hold to stretch to 1280 × 720. Tap again to return to portrait. |
| Hold **C5 再起動** | Power-cycle the C5 independently. Tap **STOP** to stop reception and switch off USB-A. |

One receiver visits the four channels in sequence. During video, the lower traces are frozen. **HOLD** shows their age. Signal levels are relative, on a 0–100 scale.

## Results and limits

The C5 outputs six bits of composite video and a 40 MHz clock. USB carries power and control. In **v0.8.0** the Tab5 uses both P4 cores and PIE vector instructions to recover **512 × 240 luma samples per field** and 128 × 120 samples per chroma component. The Pixel Processing Accelerator (PPA) scales one image while the CPU processes the next. Portrait and landscape fit preserve 4:3.

An instrumented build repeatedly decoded a single saved NTSC color field from E1 on the Tab5. It averaged **59.95 fps in portrait and 59.94 fps in landscape 4:3**. The regular build reached 59.98 fps in both layouts with the C5 monochrome test raster. The original v0.8.0 passed an operator check. Sustained live camera rates for this version and end-to-end latency remain unmeasured.

See the [benchmark conditions and limitations](docs/benchmarks.md) and [detailed performance report in Japanese](PERFORMANCE.md). The exact test-pattern comparison still reports a mismatch.

## Source and credits

This is an independent project. The original code here is licensed under [GPL-3.0-only](LICENSE). Third-party code, fonts and marks retain their own terms. See [attribution and changes](licenses/THIRD_PARTY.md) and [upstream branding terms](https://github.com/Twotoz/C5VRX/blob/ba945b0e516c99e62250d20e41807caa6dc30fc4/assets/BRANDING.md). The [official receiver site](https://twotoz.github.io/C5VRX/) links to its community.
