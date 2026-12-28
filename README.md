# MAD FPV Monitor

[日本語ガイド](README.ja.md) · [Wiring diagram / 配線図](docs/wiring.pdf) · [Bench measurements](docs/benchmarks.md) · [Build & test](docs/build.md)

Turn an **M5Stack Tab5** and a **Seeed Studio XIAO ESP32-C5** into a portable 5.8 GHz analog FPV monitor. Leave it on the pit table. When a transmitter on a watched channel comes on, the screen switches from four signal traces to its camera feed. Tap the picture for a landscape view.

| Watch four channels | View one feed | Set the four slots |
|:--:|:--:|:--:|
| ![Four signal traces and an E1 candidate](docs/images/simulated-auto.png) | ![Color bars above held signal traces](docs/images/simulated-hold.png) | ![Touch channel picker](docs/images/channels.png) |

*These are renders of the firmware UI with simulated signals, color bars and illustrative counters. The interface uses Japanese and English labels.*

[Read the development story in Japanese](docs/first-video.ja.md) for the first monochrome images, the original B1 log and the path from a USB prototype to the eight-wire video connection.

**v0.9.1 Preview · Ground testing only.** Do not use this experimental receiver to pilot an aircraft. A tap or signal loss can interrupt the picture. Camera-to-screen latency has not been measured.

## What you need

- M5Stack Tab5 with 16 MB flash. Tested on ESP32-P4 revision 1.3. The updater targets revisions 0.1–1.99. Revision 3.x is unsupported.
- XIAO ESP32-C5 with a suitable receive antenna. The WATCH4 build was tested on the standard 8 MiB board.
- USB-A to USB-C **data** cable, a short eight-wire harness and a mating M5-Bus connector. A USB-C data cable for setting up the Tab5.
- Tab5 firmware **v0.9.1** and one of the receiver options below. No PC is needed during normal operation.

| Receiver firmware | Available modes |
|---|---|
| [C5VRX-5 5.0.633](https://github.com/Twotoz/C5VRX/tree/ba945b0e516c99e62250d20e41807caa6dc30fc4) | Saved channel via **STOP → LIVE**, wiring test and test raster |
| [WATCH4 5.0.633-watch.3](docs/build.md#build-watch4-for-the-xiao) | All of the above plus automatic selection at boot, four-channel monitoring, the waterfall and tap-to-tune |

**Choose the right download.** `tab5-analog-fpv-v0.9.1.zip` contains the Tab5 images and updater. For AUTO and WATERFALL, also get `tab5-analog-fpv-v0.9.1-source.zip` and build WATCH4 with ESP-IDF 6.0.2. If the XIAO already runs `5.0.633-watch.3` with D10 enabled, only the Tab5 needs updating. The two archives contain no C5 image. Check both files against `SHA256SUMS` before use.

WATCH4 is an independent modification of [C5VRX by Twotoz and the C5VRX contributors](https://github.com/Twotoz/C5VRX). It uses the upstream RF receiver, demodulator, analog video detector and six-bit output. WATCH4 adds USB requests for four measurements at a time and temporary channel selection. The [official C5VRX website](https://twotoz.github.io/C5VRX/) has the Discord invite.

## First setup

1. **Keep the boards disconnected from each other.** [Install the Tab5 app](docs/build.md#install-the-tab5-app). On its first boot, tap **STOP** and check for `USB-A OFF`. Set up the C5 separately. Enable **EXPERIMENTAL → Clock Pin D10** on the C5 and power-cycle it. [Check D10 before wiring](docs/build.md#check-the-receiver-before-wiring).
2. Remove batteries, USB and all external power from both boards. Follow the [eight-wire diagram](docs/wiring.pdf) and [pin table](docs/hardware.md). Check continuity and adjacent pins before connecting USB. Never power this harness with the previous PitScope firmware.
3. Connect the XIAO to the Tab5 USB-A port with the data cable. This cable supplies the C5. Do not add a 5 V or 3.3 V wire. Power the Tab5.
4. With the transmitter off, press **STOP**, then tap **TEST** briefly. Check all eight code patterns and the 60-second stream result. Read [what the result means](docs/hardware.md#checking-the-bus) before using LIVE or AUTO.

## At the pit table

| Action | What happens |
|---|---|
| Boot with WATCH4 or tap **AUTO** | Scan the saved channels. After two qualifying sweeps, try the first candidate in screen order. Resume scanning after signal loss. |
| Tap **4CH MONITOR** | Keep scanning even if video is detected. |
| Tap **WATERFALL** | Pick the saved four, an eight-channel band, or **ALL**. Tap a name or color column to tune temporarily. **BACK / WF** resumes that scan. |
| Tap a channel | Stay on it through signal loss. Tap **AUTO** to release it. |
| Tap **STOP → 局の設定** | Choose a slot, a frequency and **保存** to save. Defaults are E2, E1, F3, F5. |
| Tap live video | Switch from portrait to 960 × 720 landscape with 4:3 proportions. Hold to stretch to 1280 × 720. Tap again to return to portrait. |
| Hold **C5 再起動** | Power-cycle the C5 independently. Tap **STOP** to stop reception and switch off USB-A. |

One receiver visits channels in sequence. During video, scanning pauses. **4CH WATCH** retains the last traces with a HOLD timer. Waterfall tuning shows the current channel’s live reception data. Signal levels use a relative 0–100 scale.

### Startup and waterfall preview

During [startup](docs/images/startup.png) only **STOP** accepts touch input. The countdown ends when USB enumeration begins. The overlay clears after receiver identification. Open **STOP → 局の設定 → LICENSES** to read the [credits](docs/images/licenses.png) again.

The existing WATCH4 firmware supplies four channel measurements per request. A sweep uses one request for [4CH](docs/images/waterfall-4ch.png), two for [one band](docs/images/waterfall.png) and twelve for [ALL](docs/images/waterfall-all.png). Columns show up to 24 measurements, newest at the bottom. The previews use simulated input.

- In ALL, the [first four measurements](docs/images/waterfall-first.png) appear immediately on receipt. Headers include measurements from other filters within the last ten seconds. Gray means no fresh reading. **PEAK** identifies the highest nonzero reading in that window. Blue through red shows increasing relative strength.
- **VIDEO HITS** shows up to three consecutive detections of a video candidate, separately from signal level. Tap a channel to check for sync. **SCAN** shows progress through the 48 IDs and the elapsed time of the last completed sweep.
- In the [tuned view](docs/images/waterfall-hold.png), **RF LEVEL** shows the last 24 C5 status readings for the selected channel. The graph clears after six seconds without a report. **H-SYNC LINES** shows the number of lines with detected horizontal sync out of all active lines in the current field. The buttons below switch channels. Manual tuning continues through [signal loss](docs/images/waterfall-no-sync.png). **BACK / WF** resumes the original scan.

Use ALL for an initial survey, then narrow the range for quicker updates. Over nine sweeps on v0.9.1, the first four readings arrived after a median of **0.53 s** and a complete sweep took **5.85 s**. Each channel updates once per sweep.

## Results and limits

The C5 outputs six bits of composite video and a 40 MHz clock. USB carries power and control. The Tab5 uses both P4 cores and PIE vector instructions to recover **512 × 240 luma samples per field** and 128 × 120 samples per chroma component. The Pixel Processing Accelerator (PPA) scales one image while the CPU processes the next. Portrait and landscape fit preserve 4:3.

With a live E1 NTSC camera, v0.9.1 averaged **59.91 fps in portrait over 16.76 s and 59.96 fps in landscape 4:3 over 3.77 s** of continuous update intervals. The video queue stayed below capacity on one live return to portrait and 14 returns using the C5 monochrome raster. Two estimated field misses occurred during the initial fixed-channel segment. Long-term stability and camera-to-screen latency remain unmeasured.

See the [benchmark conditions and limitations](docs/benchmarks.md) and [detailed performance report in Japanese](PERFORMANCE.md). The exact test-pattern comparison still reports a mismatch.

## Source and credits

This is an independent project. The original code here is licensed under [GPL-3.0-only](LICENSE). Third-party code, fonts and marks retain their own terms. See [attribution and changes](licenses/THIRD_PARTY.md) and [upstream branding terms](https://github.com/Twotoz/C5VRX/blob/ba945b0e516c99e62250d20e41807caa6dc30fc4/assets/BRANDING.md). The [official receiver site](https://twotoz.github.io/C5VRX/) links to its community.
