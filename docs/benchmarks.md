# Bench measurements

[Home](../README.md) · [Detailed Japanese lab notes](../TECHNICAL.md) · [Measurement tool](../tools/video_rate.py)

The Tab5 app and C5 firmware revisions matter. No camera-to-panel latency measurement is available. Display rates cover continuous update intervals. Reacquisition and layout changes are excluded.

## Progressive ALL and portrait return · Tab5 v0.9.1 with WATCH4 5.0.633-watch.3

The Tab5 application matched all 1,265,696 bytes read back from flash. The C5, its wiring, and the four saved channels stayed the same. The display now reserves one page for portrait and cycles through three other pages in landscape. Returning to the portrait controls avoids a 1,843,200-byte screen restore.

### How soon are the readings available?

Before the operator selected E1, the receiver completed nine ALL sweeps. Every sweep reported all twelve groups in order. The first group contains R1–R4. Channels farther down the screen must wait for their own group. The table uses device time from the first request in each sweep. For comparison, the Mac received the first group 671 ms after sending `WF ALL` in this run.

| Interval | Samples | Median | Range |
|---|---:|---:|---:|
| First four in ALL | 9 | 529 ms | 143–538 ms |
| Each group of four | 108 | 531 ms | 143–1,530 ms |
| All 48 | 9 | 5,851 ms | 5,255–6,728 ms |

The UI now presents results as they arrive. The C5 still measures each channel once per sweep. In sweep ten, E1 reported a relative level of 46 and one video hit at 28/48. The operator selected it at 40/48. The display retained nine complete sweeps while tuned. Color sync followed the tune request after 1.028 s.

In a separate run with the transmitter off, the initial AUTO request needed one retry after the C5 powered up. We then checked all eight filters with no further retries. All 312 groups arrived in order across 26 complete ALL sweeps, including two sweeps after the 24-row history filled. The first group took a median of 529 ms (143–538 ms). Full sweeps took a median of 5,593.5 ms (4,082–6,420 ms). AUTO resumed scanning the four saved slots afterward.

### Camera and layout changes

The operator confirmed visible camera video, the portrait status area and a smooth return from landscape. The first segment used E1 from ALL in portrait. AUTO then selected E1 again. The operator switched to landscape and back in that second segment. AUTO resumed scanning after signal loss.

| E1 NTSC | Updates | Intervals | Active time | Mean rate | Longest interval |
|---|---:|---:|---:|---:|---:|
| Portrait, both segments | 1,007 | 1,004 | 16.759594 s | 59.91 fps | 43.79 ms |
| Landscape 4:3, AUTO | 227 | 226 | 3.769290 s | 59.96 fps | 30.29 ms |

The decoder classified 1,217 of 1,234 updates as color. Two estimated field misses occurred before the first layout change. The count stayed at two through the return to portrait. Peak queue depth was two. No video queue errors, DMA drops or bad EOFs were reported. The return call took 9.24 ms. This measures software execution inside `ui_set_layout`. It excludes touch response and LCD scanout. This short run included one return to portrait with a real camera.

### Repeated returns with no transmitter

The C5 monochrome DAC raster drove 4,172 updates over about 69.65 seconds. Ten changes went from 4:3 back to portrait. Four more visited both landscape modes before returning to portrait, alternating the order. The first four cycles used the same 2.8 s steps as the earlier test and the rest used 1.85 s steps.

| C5 test raster | Updates | Active time | Mean rate | Longest interval |
|---|---:|---:|---:|---:|
| Portrait | 1,939 | 32.023539 s | 60.08 fps | 24.08 ms |
| Landscape 4:3 | 1,790 | 29.548832 s | 60.10 fps | 30.29 ms |
| Landscape stretched | 443 | 7.326646 s | 59.92 fps | 30.29 ms |

The queue peaked at one, down from five in the previous raster test. No queue errors occurred in 14 returns, compared with one in four on v0.9.0. The median return call took 4.792 ms and the longest took 10.684 ms. No loss of sync, estimated field misses or DMA drops occurred during this test. Short active intervals can yield averages slightly above 60 fps.

## Waterfall and live camera · Tab5 v0.9.0 with WATCH4 5.0.633-watch.3

The ESP32-P4 rev. 1.3 ran the packaged v0.9.0 application after a byte-for-byte read-back check. The C5 firmware stayed unchanged. The sweep measurements below cover the first pass through the filters, ending when the operator tapped E1 in ALL.

| Filter | Rows timed / completed | Median per row | Range |
|---|---:|---:|---:|
| Saved E2 / E1 / F3 / F5 | 25 / 27 | 483 ms | 143–541 ms |
| R, A, B, E, F, L · 6 rows each | 36 / 36 | 984 ms | 617–1,076 ms |
| ALL · 48 channels | 6 / 6 | 5,225.5 ms | 4,412–7,160 ms |

Each distinct completed row in `TAB5_WF` contributes its last reported duration once. Two fast rows in 4CH finished between reports. Each ALL row requires twelve four-channel requests. The longest row included four BUSY responses. No request timed out during the sweeps.

The operator selected E1 (5705 MHz) on the touchscreen and confirmed a live camera image in both layouts across two transmitter power cycles. The second test started in landscape via USB-C `FULL`. The waterfall stayed at six rows while tuned, including during signal loss. **BACK / WF** resumed ALL and rows seven through nine completed.

| E1 NTSC | Updates | Intervals | Active time | Mean rate | Longest interval |
|---|---:|---:|---:|---:|---:|
| Portrait 640 × 480 | 1,125 | 1,122 | 18.779603 s | 59.75 fps | 76.61 ms |
| Landscape 4:3 960 × 720 | 320 | 319 | 5.313344 s | 60.04 fps | 30.30 ms |

The final `TAB5_RATE` counters track completed display updates. They cannot establish how many unique images the camera produced. The decoder classified 1,435 of 1,445 updates as color. Both signal losses coincided with the ends of the camera feeds. DMA drops and bad EOF counts were zero. A `VIDEO QUEUE` event occurred 35 ms after the return to portrait. The receiver recovered automatically. A separate C5 monochrome raster test reproduced this once in four returns to portrait, also 35 ms after the layout change.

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
