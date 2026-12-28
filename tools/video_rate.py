"""Report Tab5 display updates from a saved USB-C log. No device access."""
import argparse
from dataclasses import dataclass
from pathlib import Path
import re


@dataclass(frozen=True)
class Sample:
    run: int
    layout: str
    lost: int
    retries: int
    us: int
    updates: int
    skipped: int
    dropped: int
    eof: int
    missed: int
    repeated: int

    def continues(self, prev):
        return (self.run == prev.run and self.layout == prev.layout
                and self.lost == prev.lost and self.retries == prev.retries
                and self.us > prev.us and self.updates >= prev.updates)


def samples(lines):
    """Match the VIDEO / DRAW report pair. None ends a continuous segment."""
    video = None
    for line in lines:
        if re.search(r"\b(TAB5_(VIEW|BOOT|RESULT)|rst:|Guru Meditation)", line):
            video = None
            yield None
            continue
        match = re.search(r"\bTAB5_(VIDEO|DRAW) (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        fields = dict(re.findall(r"(\w+)=(\S+)", data))
        if kind == "VIDEO":
            if video is not None:
                yield None
            video = fields
            continue
        v, video = video, None
        if not v or v.get("run") != fields.get("run") or v.get("lock") != "1":
            yield None
            continue
        try:
            mode = fields["layout"]
            counter = {"PANEL": "panel", "FIT": "flips", "WIDE": "flips"}[mode]
            yield Sample(int(v["run"]), mode, int(v["lost"]), int(v["retries"]),
                         int(fields["us"]), int(fields[counter]), int(v["skip"]),
                         int(v["drops"]), int(v["eof"]), int(v.get("miss", -1)),
                         int(v.get("repeat", -1)))
        except (KeyError, ValueError):
            yield None  # truncated line or unsupported layout
    yield None


def intervals(lines):
    start = prev = None
    for row in samples(lines):
        if not (row and prev and row.continues(prev)):
            if start and prev != start:
                yield start, prev
            start = row
        prev = row


def outcome(lines):
    """A good rate before a reset is not evidence of a completed trial."""
    run = result = power = None
    resets = 0
    for line in lines:
        if re.search(r"\b(TAB5_BOOT|rst:|Guru Meditation)", line):
            if run is not None and result is None:
                resets += 1
                run = None
            continue
        match = re.search(r"\bTAB5_(VIDEO|RESULT) (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        fields = dict(re.findall(r"(\w+)=(\S+)", data))
        if kind == "VIDEO" and (fields.get("run") != run or fields.get("lock") == "1"):
            run, result, power = fields.get("run"), None, None
        elif kind == "RESULT" and fields.get("mode") in ("LIVE", "DAC"):
            run, result, power = fields.get("run"), fields.get("result"), fields.get("power")
    return result or "INCOMPLETE", power or "unknown", resets


def session_metrics(lines):
    """Return the last run's final per-layout measurements, if complete.

    STATUS can repeat the result. Clear old measurements on a new run,
    reboot or subsequent live video, including when the file is truncated.
    """
    run = None
    results, fields = {}, {}
    complete = False
    for line in lines:
        if re.search(r"\b(TAB5_BOOT|rst:|Guru Meditation)", line):
            run, results, fields, complete = None, {}, {}, False
            continue
        match = re.search(r"\bTAB5_(START|VIDEO|FIELD|RATE|RESULT) (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        row = dict(re.findall(r"(\w+)=(\S+)", data))
        if not row.get("run"):
            continue
        if row["run"] != run or kind == "START" or (kind == "VIDEO" and row.get("lock") == "1"):
            run, results, fields, complete = row["run"], {}, {}, False
        if kind == "RESULT":
            complete = row.get("mode") in ("LIVE", "DAC") and bool(row.get("result"))
        if row.get("layout") not in ("PANEL", "FIT", "WIDE"):
            continue
        try:
            if kind == "FIELD":
                n = int(row["n"])
                stats = {}
                for stage, prefix in (("decode", ""), ("ppa", "ppa_"),
                                      ("sum", "sum_"), ("ready", "ready_")):
                    avg, peak, over = (int(row[prefix+k]) for k in ("avg_us", "max_us", "over16"))
                    if not (0 < n and 0 < avg <= peak and 0 <= over <= n
                            and (over > 0) == (peak > 16000)):
                        raise ValueError("invalid field duration")
                    stats[stage] = (n, avg, peak, over)
                # Each average is independently truncated to microseconds.
                floor_sum = stats["decode"][1] + stats["ppa"][1]
                if (0 <= stats["sum"][1] - floor_sum <= 1
                        and all(a <= b for a, b in zip(stats["sum"], stats["ready"]))):
                    fields[row["layout"]] = stats
                continue
            if kind != "RATE":
                continue
            updates, intervals, us, reported = (int(row[k]) for k in
                                                 ("updates", "intervals", "active_us", "fps100"))
            if (0 < intervals < updates and us > 0
                    and reported == (intervals * 100_000_000 + us // 2) // us):
                results[row["layout"]] = (updates, intervals, us)
        except (KeyError, ValueError):
            continue
    return (results, fields) if complete else ({}, {})


def session_rates(lines):
    """Final presentation rates without the optional decoder timings."""
    return session_metrics(lines)[0]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", type=Path, nargs="+")
    for path in parser.parse_args().logs:
        print(path.name)
        with path.open(encoding="utf-8-sig", errors="replace") as source:
            segments = list(intervals(source))
            source.seek(0)
            result, power, resets = outcome(source)
            source.seek(0)
            rates, fields = session_metrics(source)
        if not segments and not rates:
            print("No two locked samples in the same layout.")
        for start, end in segments:
            seconds = (end.us - start.us) / 1e6
            frames = end.updates - start.updates
            extra = ""
            if min(end.missed, start.missed, end.repeated, start.repeated) >= 0:
                extra = f" miss={end.missed-start.missed} repeat={end.repeated-start.repeated}"
            print(f"run={end.run} {end.layout:5} {seconds:7.3f} s {frames:5} updates "
                  f"{frames / seconds:5.2f} fps   skip={end.skipped-start.skipped} "
                  f"drop={end.dropped-start.dropped} eof={end.eof-start.eof} "
                  f"total_lost={end.lost} total_retries={end.retries}{extra}")
        for mode, (updates, count, us) in rates.items():
            print(f"final {mode:5} {us / 1e6:7.3f} s {updates:5} updates "
                  f"{count * 1e6 / us:5.2f} fps ({count} intervals)")
        for mode, stats in fields.items():
            for stage, (n, avg, peak, over) in stats.items():
                print(f"field {mode:5} {stage:6} avg={avg/1000:.3f} ms max={peak/1000:.3f} ms "
                      f"over16={over}/{n}")
        print(f"last_result={result} power={power} resets_during_video={resets}")


if __name__ == "__main__":
    main()
