"""Optional host test fixtures. These files stay out of firmware and release ZIPs."""
import hashlib
from pathlib import Path
from urllib.request import urlopen

DEST = Path(__file__).resolve().parents[1] / ".local" / "ref"
REF = "ba945b0e516c99e62250d20e41807caa6dc30fc4"
HASHES = {
    "dac_check.h": "ae6c24ca7a0b22b43049459f92f835a6aaf63839ea1a49244397809c5eea3413",
    "experimental.h": "54c26b190f9ab97ddc18f2d932d25a9073a5db3c036736244bbc96308a3cc1d7",
    "menu_font.h": "3964a20f5d0c0d6b2ddf4892374cd6adfc2fe4a09fca428cb5c4914ebd93f3d3",
    "menu_logo.h": "de1dcc091f254f28bcb419922d94a1785eee4b0d593f19f202d679b7298ffdbe",
    "menu_raster.c": "269b3596bd9797e449af282c1ed4690c10bfb762cfb40a50501d805becc76971",
    "menu_raster.h": "44ff4a240bd89569efde2954aa7592684e6461b0b338d61a3ad1a131ff0fa942",
    "menu_ui.c": "b3489b3127e7bc5aababeb56ed29d10fce4f461d15f31d5ca858adaf3a0330db",
    "menu_ui.h": "0a14a0bb9df7ae9f688b3eb90832fe0fef18a0f53ab020024bd430968e18d525",
}


def main():
    DEST.mkdir(parents=True, exist_ok=True)
    for name, expected in HASHES.items():
        file = DEST / name
        if file.is_file():
            data = file.read_bytes()
        else:
            url = f"https://raw.githubusercontent.com/Twotoz/C5VRX/{REF}/main/{name}"
            with urlopen(url, timeout=30) as r:
                data = r.read()
        data = data.replace(b"\r\n", b"\n").rstrip() + b"\n"
        if hashlib.sha256(data).hexdigest() != expected:
            raise ValueError(f"Unexpected reference {name}")
        if not file.is_file():
            file.write_bytes(data)
    print("Verified C5VRX-5 DAC reference files at", REF)


if __name__ == "__main__":
    main()
