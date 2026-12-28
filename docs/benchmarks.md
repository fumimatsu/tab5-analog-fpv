# Bench measurements

[Home](../README.md) · [Detailed Japanese lab notes](../TECHNICAL.md) · [Measurement tool](../tools/video_rate.py)

The table summarizes **previous hardware runs**. The Tab5 app and C5 firmware revisions matter. No camera-to-panel latency measurement is available. These figures describe display updates during continuous intervals. Reacquisition and layout changes are excluded.

## Tab5 v0.8.0 with WATCH4 5.0.633-watch.3

These are measurements from the original implementation. The packaged build was compiled separately. The operator confirmed the original version worked on hardware. No sustained live-camera rate was recorded for the final 512-point luma and 128-point chroma decoder.

| Input and build | Portrait 640 × 480 | Landscape 960 × 720 | Stretched 1280 × 720 |
|---|---:|---:|---:|
| Saved E1 NTSC color field, instrumented build | 59.95 fps | 59.94 fps | 59.99 fps |
| C5 monochrome test raster, regular build | 59.98 fps | 59.98 fps | 59.96 fps |

The replay reused one field. The input capture path stayed active. Across 145.16 seconds of continuous display intervals, all 8,707 images decoded in under 16 ms. Decoding and PPA conversion overlap on successive images. Their combined time for one image averaged 23.969 ms in landscape 4:3. This measures processing time only. The longest update interval in that layout was 30.302 ms.

The regular build received 3,669 monochrome test fields in 61.288 seconds including four view changes. Separately, all eight fixed codes and 60 seconds of streaming passed. The static comparison differed at 827,217 of 137,223,360 points (0.603%). The test still reports `compare=FAIL`. The cause remains unconfirmed.

See [processing measurements](../PERFORMANCE.md) and [v0.8.0 hardware results](../TECHNICAL.md#v080-の512点表示2026年12月28日). Capture a USB-C log through STOP and STATUS. Run `python tools/video_rate.py bench.log` to see per-layout update rates and timing for decode, PPA, their sum and time to display submission.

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
