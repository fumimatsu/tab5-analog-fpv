#!/usr/bin/env python3
"""Build tree overlay for C5VRX by Twotoz and the C5VRX contributors.
Source https://github.com/Twotoz/C5VRX · https://twotoz.github.io/C5VRX/
See c5/README.md. This script does not access a board or download code.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import re

HERE = Path(__file__).resolve().parent
PIN = "ba945b0e516c99e62250d20e41807caa6dc30fc4"
MARKER = ".tab5-watch-source"


def one(s, before, after):
    if s.count(before) != 1:
        raise ValueError(f"Unexpected source near {before!r}")
    return s.replace(before, after)


def prepare(repo, dest):
    def git(*args):
        return subprocess.check_output(["git", "-C", str(repo), *args])

    if git("rev-parse", "HEAD").decode().strip() != PIN:
        raise ValueError("Expected C5VRX-5 5.0.633 at " + PIN)
    flag = dest / MARKER
    if dest == repo or repo in dest.parents or dest in repo.parents:
        raise ValueError("Use a separate output directory beside the checkout")
    if dest.exists() and (not flag.is_file() or flag.read_text().strip() != PIN):
        raise ValueError("Use a fresh directory for this generated C5 build")
    dest.mkdir(parents=True, exist_ok=True)
    flag.write_text(PIN + "\n")
    wire = (HERE.parent / "main/watch_wire.h").read_text(encoding="utf-8")
    version = re.search(r'^#define W4_VERSION "([0-9a-z.-]+)"$', wire, re.M)[1]
    if len(version) >= 28:
        raise ValueError("Version won't fit on Tab5")
    # Read committed blobs, never a dirty SDK configuration or local binaries.
    files = git("ls-tree", "-r", "--name-only", PIN, "--", "main", "LICENSE", "README.md",
                "CMakeLists.txt", "partitions.csv", "sdkconfig.defaults").decode().splitlines()
    for name in files:
        out = dest / name
        if name == "main/menu_logo.h":
            # On a repeated preparation, discard only an unchanged generated copy.
            if out.is_file() and out.read_bytes() == git("show", PIN + ":" + name):
                out.unlink()
            continue
        data = git("show", PIN + ":" + name)
        out.parent.mkdir(parents=True, exist_ok=True)
        if name not in ("main/control.c", "main/console.c", "main/receiver.c",
                        "main/menu_ui.c", "main/menu_ui.h", "CMakeLists.txt"):
            out.write_bytes(data)
            continue
        s = data.decode().replace("\r\n", "\n")
        if name == "CMakeLists.txt":
            s = one(s, "if(DEFINED C5VRX5_VERSION)",
                    f'set(C5VRX5_VERSION "{version}")\nset(C5VRX5_COMMIT "{PIN}-tab5-watch")\n'
                    'if(DEFINED C5VRX5_VERSION)')
        elif name == "main/menu_ui.c":
            # Keep the progress bar and calibration warning without the upstream art.
            s = one(s, '#include "menu_logo.h"\n', "")
            start = s.index("    const int x0 = (W - (int)MENU_LOGO_WIDTH)")
            end = s.index("    if (needs_calibration)", start)
            s = s[:start] + """    text_box("WATCH4 UNOFFICIAL", 12, 17, W - 24, ALIGN_CENTER, FONT_TEXT, MENU_INK_WHITE);
    const int bw = 120;
    meter((W - bw) / 2, 32, bw, percent);
""" + s[end:]
        elif name == "main/menu_ui.h":
            s = one(s, "the C5VRX logo (menu_logo.h)", "the independent WATCH4 label")
        elif name == "main/console.c":
            s = one(s, "static void console_task(void *arg)",
                    '#include "watch_console.inc"\n\nstatic void console_task(void *arg)')
            anchor = "        while (xQueueReceive(s_keys, &c, pdMS_TO_TICKS(100)) == pdTRUE) {"
            s = one(s, anchor, anchor + """
            if (watch_byte(c)) {
                sense_until = level_until = 0;
                continue;
            }""")
            s = one(s, "C5VRX5 version=%s demod=", "C5VRX5 version=%s watch4=1 demod=")
        elif name == "main/control.c":
            # The original b, c, s, BOOT button and menu keep saving settings.
            s = one(s, "void control_print(void)\n{",
                    "void control_print(void)\n{\n    watch_print();")
            s = one(s, "void control_print_beat(void)\n{",
                    "void control_print_beat(void)\n{\n    if (s_watch_active) return;")
            s = one(s, "static void after_retune(void)", "static void retuned(bool persist)")
            s = one(s, "    settings_save();\n    profile_channel_changed();",
                    "    if (persist) settings_save();\n    profile_channel_changed();")
            s = one(s, "static void scan(void)",
                    'static void after_retune(void) { retuned(true); }\n\n'
                    '#include "watch_control.inc"\n\nstatic void scan(void)')
            s = one(s, "    const bool output_set = c >= CONTROL_OUTPUT_SET",
                    "    if ((unsigned)c & W4_COMMAND) { watch_command((unsigned)c); return; }\n"
                    "    const bool output_set = c >= CONTROL_OUTPUT_SET")
        else:
            s = one(s, "        flightlog_event(FLOG_E_PAUSE, d, sizeof(d));",
                    '        if (strcmp(s_pause_tag, "WATCH4") != 0)\n'
                    '            flightlog_event(FLOG_E_PAUSE, d, sizeof(d));')
        if name.startswith("main/"):
            s = "/* Modified 2026-12-28 for Tab5 WATCH4. See TAB5-WATCH.md. */\n" + s
        else:
            s = "# Modified 2026-12-28 for Tab5 WATCH4. See TAB5-WATCH.md.\n" + s
        out.write_bytes(s.encode("utf-8"))
    for name in ("watch_console.inc", "watch_control.inc"):
        shutil.copyfile(HERE / name, dest / "main" / name)
    (dest / "main/watch_wire.h").write_bytes(wire.encode("utf-8"))
    shutil.copyfile(HERE / "README.md", dest / "TAB5-WATCH.md")
    print(f"Prepared {version} in {dest}")


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("source", type=Path)
    ap.add_argument("destination", type=Path)
    args = ap.parse_args()
    prepare(args.source.resolve(), args.destination.resolve())
