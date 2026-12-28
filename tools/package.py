"""Package only reviewed build artifacts, notices and source files. No board access."""
import argparse
import json
import re
from pathlib import Path

from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

from preview_png import NAMES

from flash import BUILD, PARTS, ROOT, images, sha

DIST = ROOT / "dist"


def save(path, items):
    with ZipFile(path, "w", compression=ZIP_DEFLATED, compresslevel=9) as out:
        for name, data in sorted(items.items()):
            entry = ZipInfo(path.stem + "/" + name, date_time=(2026, 12, 28, 0, 0, 0))
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            out.writestr(entry, data, compress_type=ZIP_DEFLATED, compresslevel=9)
    with ZipFile(path) as check:
        if check.testzip() is not None or len(check.namelist()) != len(items):
            raise ValueError("ZIP verification failed")
        for name, data in items.items():
            if check.read(path.stem + "/" + name) != data:
                raise ValueError(name)
    print(path.name, path.stat().st_size, sha(path.read_bytes()))


def main():
    args = argparse.ArgumentParser()
    args.add_argument("--wiring", type=Path, default=ROOT / "docs" / "wiring.pdf")
    options = args.parse_args()
    DIST.mkdir(exist_ok=True)
    live = images()
    version = live["app"][48:80].split(b"\0", 1)[0].decode("ascii")
    project = (ROOT / "CMakeLists.txt").read_text(encoding="utf-8")
    if not re.fullmatch(r"\d+\.\d+\.\d+", version) or (
        f"project(tab5_c5rx_test VERSION {version})" not in project.splitlines()
    ):
        raise ValueError("Application version differs from source. Rebuild before packaging.")
    base = f"tab5-analog-fpv-v{version}"
    metadata = json.loads((BUILD / "flasher_args.json").read_text(encoding="utf-8"))
    if metadata["flash_files"] != {hex(o): name for o, _, name in PARTS.values()}:
        raise ValueError("Unexpected IDF flash layout")
    common = {}
    for file in ["README.md", "README.ja.md", "LICENSE", "CHANGELOG.md",
                 "docs/hardware.md", "docs/build.md", "docs/benchmarks.md",
                 # The two public prototype images and the short B1 log are
                 # explicit exceptions. Never sweep a lab directory for media.
                 "docs/first-video.ja.md", "docs/first-video/mac-b1-field.png",
                 "docs/first-video/tab5-b1-48.jpg", "docs/first-video/usb-b1.log.txt",
                 "TECHNICAL.md", "PERFORMANCE.md", "c5/README.md", "flash.ps1", "tools/flash.py",
                 "tools/video_rate.py", "dependencies.lock"]:
        common[file] = (ROOT / file).read_bytes()
    for license_name in ("Apache-2.0.txt", "C5VRX-GPL-3.0.txt", "CC0-1.0.txt",
                         "ESP-IDF-NOTICES.txt", "COPYING.NEWLIB", "COPYING.RUNTIME",
                         "LVGL-MIT.txt", "OFL.txt", "THIRD_PARTY.md"):
        path = "licenses/" + license_name
        common[path] = (ROOT / path).read_bytes()
    common["docs/wiring.pdf"] = options.wiring.read_bytes()
    if not common["docs/wiring.pdf"].startswith(b"%PDF"):
        raise ValueError("Invalid wiring guide")
    for stem in NAMES:
        name = stem + ".png"
        data = (ROOT / "build-host" / name).read_bytes()
        if not data.startswith(b"\x89PNG"):
            raise ValueError("Invalid preview: " + name)
        common["docs/images/" + name] = data
    firmware = dict(common)
    hashes = {}
    for key, (_, _, path) in PARTS.items():
        firmware["build/" + path] = live[key]
        hashes[path] = sha(live[key])
    firmware["build/sha256.json"] = (json.dumps(hashes, indent=2) + "\n").encode()
    save(DIST / (base + ".zip"), firmware)
    sources = dict(common)
    for file in [ROOT / ".gitignore", ROOT / "CMakeLists.txt", ROOT / "sdkconfig.defaults",
                 ROOT / "c5/prepare.py", ROOT / "c5/watch_console.inc", ROOT / "c5/watch_control.inc",
                 *(ROOT / "main").glob("*"), *(ROOT / "test").glob("*"), *(ROOT / "tools").glob("*.py")]:
        if file.is_file() and (file.suffix in {".c", ".S", ".h", ".inc", ".py", ".lock", ".defaults"}
                               or file.name in {".gitignore", "CMakeLists.txt", "idf_component.yml"}):
            sources[file.relative_to(ROOT).as_posix()] = file.read_bytes()
    # The P4 build uses assembly that the native host tests do not compile.
    for name in re.findall(r'"([^"]+\.(?:c|cpp|S))"', sources["main/CMakeLists.txt"].decode()):
        if "main/" + name not in sources:
            raise ValueError("Missing firmware source: " + name)
    save(DIST / (base + "-source.zip"), sources)
    archives = [DIST / (base + suffix) for suffix in (".zip", "-source.zip")]
    sums = "".join(f"{sha(path.read_bytes())}  {path.name}\n" for path in archives)
    (DIST / "SHA256SUMS").write_bytes(sums.encode("ascii"))



if __name__ == "__main__":
    main()
