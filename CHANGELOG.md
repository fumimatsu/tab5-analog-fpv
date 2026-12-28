# Changelog

## 0.9.1 · 2026-12-28 · Preview

- Show each group of four as soon as its reply is validated in ALL. Highlight fresh measurements and count consecutive video detections separately.
- Show live RF history and horizontal sync in portrait during waterfall tuning. Keep a row of channel buttons.
- Reserve the portrait framebuffer and rotate three independent landscape pages. Returning to portrait no longer requires a full screen copy.
- Verified [progressive scans and live E1 video](docs/benchmarks.md) on Tab5. One live and 14 test-pattern returns to portrait completed without a video queue error.
- Keep the existing WATCH4 receiver firmware, protocol and saved slots.

## 0.9.0 · 2026-12-28 · Preview

- Show boot progress, version and receiver attribution on the four-channel screen. Keep STOP available while the receiver starts. Add the credits page to channel settings.
- Scan four saved slots, a band or all 48 channel IDs with the existing WATCH4 protocol. Display 24 rows of relative strength. Tap to tune and return to the same range using BACK / WF.
- Checked all eight scan ranges on Tab5 and selected live E1 video from ALL by touch. [Hardware results](docs/benchmarks.md) include one automatic video queue recovery after returning to portrait.
- No changes to the receiver firmware or the shared wire format.

## 0.8.0 · 2026-12-28 · Preview

- Double luma width to 512 samples per field line. Recover each chroma component at 128 × 120 and interpolate horizontally.
- Share decoding between both P4 cores, use PIE vector operations and overlap decoding with PPA conversion.
- Update the live display, snapshots, host fixtures and timing reports. The source archive includes the P4 assembly.
- Record the [saved E1 color replay and hardware test results](docs/benchmarks.md). The 59.94 fps landscape result was measured in replay.

## 0.7.0 · 2026-12-28 · Preview

- Start AUTO at boot, power-cycle only the XIAO on request, and bound automatic recovery after missing WATCH4 responses.
- Document the eight-wire harness, receiver variants and limits of the bench tests in English and Japanese.
- Include device-free display previews, test instructions and a Tab5-only packaging workflow.

## 0.6.0 · 2026-12-28

- Add NTSC color recovery, synthetic PAL color tests and four-slot monitoring with the optional WATCH4 extension.
- Record continuous update rates separately from time spent changing layouts and reacquiring video.

## Earlier prototypes

- Capture six video bits on the falling edge of the 40 MHz clock. Test fixed codes and continuous capture separately.
- Add PPA scaling, portrait and landscape views, and completion counters for display updates.
