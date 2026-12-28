# Bench measurements

[Home](../README.md) · [Detailed Japanese lab notes](../TECHNICAL.md) · [Measurement tool](../tools/video_rate.py)

The table summarizes **previous hardware runs**. The Tab5 app and C5 firmware revisions matter. No camera-to-panel latency measurement is available. These figures describe display updates during continuous intervals. Reacquisition and layout changes are excluded.

## Camera video · Tab5 v0.6.0 and WATCH4 5.0.633-watch.3

The AUTO session retained these statistics on shutdown. The P4 restores 256 × 240 samples per field before scaling. Landscape 4:3 keeps the correct proportions on a 1280 × 720 panel.

| View | Display area | Updates | Active time | Mean update rate |
|---|---:|---:|---:|---:|
| Portrait | 640 × 480 | 337 | 6.085 s | 55.06 fps |
| Landscape 4:3 | 960 × 720 | 1,462 | 24.856 s | 58.78 fps |

The counter divides the number of completed **intervals** by their total time. A series of 337 updates has 336 intervals. The portrait counter uses video transfer completion, while the landscape counter uses the display refresh notification after a new image. The figures are not optical measurements.

- The receiver classified 1,793 of 1,799 updates as color. The run recorded no DMA drops or EOF errors, one video queue reacquisition, one loss of sync and 59 estimated skipped fields while tracking.
- A separate live NTSC trial selected E1 at 5705 MHz within eight sweeps. PAL color was checked on synthetic signals. Live PAL, sustained operation and end-to-end latency still need testing.
- With synthetic input on the P4, a separate load test reported 55.17 fps in portrait, 59.90 fps in landscape 4:3 and 54.13 fps stretched. These numbers are not the camera results.

## GPIO test · Tab5 v0.6.0

Eight fixed patterns passed. The continuous test captured 2,400,030,720 bytes in 60.001535 seconds, averaging 39.999425 million clocked samples per second. DMA drops, EOF faults, sync errors and out-of-range values were zero. The exact raster comparison **failed**. The recorded outcome was `wiring=PASS stream=PASS compare=FAIL`. The causes of the pixel-level differences have not been isolated.

## Startup and recovery · Tab5 v0.7.0

With the same receiver extension and no VTX, a reset initiated from the PC reached the first sweep report after 10.641 s. About 96 seconds of monitoring yielded 211 sweeps without a retry, selection or unexpected reboot. A receiver power cycle returned to AUTO, MONITOR and a fixed E1 selection in separate tests. A dedicated fault build discarded responses to test the bounded automatic retry. Cable removal was not tested.

## Repeating the measurements

Use a stationary NTSC camera with a moving subject. Record board revision, firmware versions, selection, display mode, active time, updates, losses, reacquisitions, DMA drops and estimated missed fields. Retain a separate counter for interruptions. Check actual movement on screen. Use the same clock origin when comparing logs. Remove identifiers from logs before sharing.

See [v0.6.0 runs](../TECHNICAL.md#v060-のカラー表示と4局ウォッチ2026年12月28日) and [v0.7.0 checks](../TECHNICAL.md#v070-の自動起動と-c5-の復旧2026年12月28日). The original USB-only PitScope receiver used a different pipeline and counters.
