"""Regression cases for the USB-C frame-rate report. No hardware required."""
from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
from video_rate import intervals, outcome, session_metrics, session_rates


def report(n, mode="FIT", run=7, lock=1, lost=0, retry=0):
    return (f"TAB5_VIDEO run={run} lock={lock} lost={lost} retries={retry} skip=0 drops=0 eof=0",
            f"TAB5_DRAW run={run} us={n*1000000} layout={mode} panel={n*25} flips={n*30}")


class VideoRateTest(unittest.TestCase):
    def test_per_layout_rates(self):
        rows = ("TAB5_RATE run=7 layout=FIT updates=602 intervals=600 active_us=10010000 fps100=5994",
                "TAB5_RATE run=7 layout=PANEL updates=51 intervals=50 active_us=1000000 fps100=5000",
                "TAB5_RESULT run=7 mode=LIVE result=STOPPED power=off")
        want = {"FIT": (602, 600, 10010000), "PANEL": (51, 50, 1000000)}
        self.assertEqual(session_rates(rows + rows), want)
        self.assertEqual(session_rates(rows[:-1]), {})
        for new in (report(1, run=8, lock=0), report(1), ("rst:0x17",)):
            self.assertEqual(session_rates(rows + new), {})
        for bad in ("active_us=0", "intervals=602", "fps100=6000", "updates=oops"):
            key = bad.split("=")[0]
            fields = [bad if f.startswith(key + "=") else f for f in rows[0].split()]
            self.assertEqual(session_rates((" ".join(fields), rows[-1])), {})

    def test_field_timings(self):
        field = ("TAB5_FIELD run=2 layout=FIT n=301 avg_us=13617 max_us=16001 over16=1"
                 " ppa_avg_us=10580 ppa_max_us=16000 ppa_over16=0"
                 " sum_avg_us=24198 sum_max_us=27580 sum_over16=301"
                 " ready_avg_us=24400 ready_max_us=46000 ready_over16=301")
        done = "TAB5_RESULT run=2 result=STOPPED reason=\"\" power=off mode=LIVE frames=301"
        rates, fields = session_metrics([field, done])
        self.assertFalse(rates)
        self.assertEqual(fields, {"FIT": {"decode": (301, 13617, 16001, 1),
                                         "ppa": (301, 10580, 16000, 0),
                                         "sum": (301, 24198, 27580, 301),
                                         "ready": (301, 24400, 46000, 301)}})
        self.assertFalse(session_metrics([field.split(" ppa_")[0], done])[1])
        self.assertEqual(session_metrics([field]), ({}, {}))
        for tail in ("TAB5_START run=3 source=USER", "TAB5_BOOT", "TAB5_VIDEO run=2 lock=1"):
            self.assertEqual(session_metrics([field, done, tail]), ({}, {}))
        for bad in ("over16=302", "max_us=16000", "avg_us=bad", "ppa_over16=1",
                    "sum_avg_us=24199", "ready_max_us=27579", "ready_over16=300"):
            key = bad.split("=")[0]
            line = " ".join(bad if x.startswith(key+"=") else x for x in field.split())
            self.assertEqual(session_metrics([line, done]), ({}, {}))

    def test_completed_updates(self):
        for mode, expected in (("PANEL", 25), ("FIT", 30), ("WIDE", 30)):
            (start, end), = intervals(report(0, mode)+report(1, mode)+report(2, mode))
            self.assertEqual(end.updates - start.updates, 2 * expected)
            self.assertEqual(end.us - start.us, 2000000)
        self.assertFalse(list(intervals(report(1, lock=0) + report(2, lock=0))))

    def test_do_not_bridge_gaps(self):
        for sep in (report(2, lock=0), report(2, mode="PANEL"), report(2, lost=1),
                    report(2, retry=1), report(2, run=8), ("TAB5_VIEW mode=FIT",),
                    ("rst:0x7",), ("TAB5_BOOT version=0.4.0",), ("TAB5_RESULT power=off",),
                    ("TAB5_VIDEO run=7 lock=1", "TAB5_DRAW run=7 layout=FIT us=123"),
                    (report(2)[0],), (report(2)[1],)):
            with self.subTest(separator=sep):
                parts = intervals(report(0)+report(1)+sep+report(3)+report(4))
                self.assertEqual([(a.us, b.us) for a, b in parts],
                                 [(0, 1000000), (3000000, 4000000)])

    def test_reset_after_successful_run(self):
        end = ("TAB5_RESULT run=7 result=STOPPED power=off mode=DAC frames=240",)
        good = report(0)+report(1)+end+report(2, lock=0)
        self.assertEqual(outcome(good), ("STOPPED", "off", 0))
        bad = good + report(1, run=8) + ("rst:0x7", "TAB5_BOOT version=0.4.0")
        self.assertEqual(outcome(bad), ("INCOMPLETE", "unknown", 1))


if __name__ == "__main__":
    unittest.main()
