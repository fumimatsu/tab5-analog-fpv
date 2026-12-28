# Changelog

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
