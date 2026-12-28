"""Build a project-local four-page DPI driver from the pinned ESP-IDF source."""
import argparse
from hashlib import sha256
from pathlib import Path


SOURCE_SHA = "7bda5a71686ba9d1507d135a1b88a2e66c881dd036fbf3389f9bf436f78e95a8"


def four_pages(data: bytes) -> bytes:
    data = data.replace(b"\r\n", b"\n")
    if sha256(data).hexdigest() != SOURCE_SHA:
        raise ValueError("Unexpected esp_lcd_panel_dpi.c. This Tab5 build requires ESP-IDF v5.4.2.")
    source = data.decode()
    # Both the framebuffer array and the DMA-list array are private to
    # this one translation unit. The public handle stays opaque.
    include = '#include "mipi_dsi_priv.h"'
    source = source.replace(include, include + """
// MAD FPV Monitor: keep a dedicated portrait page alongside three video pages.
#undef DPI_PANEL_MAX_FB_NUM
#define DPI_PANEL_MAX_FB_NUM 4""")
    start = source.index("    bool do_copy = false;")
    end = source.index("    if (!do_copy)", start)
    # Every allocated page must use the zero-copy selection path. Otherwise
    # the fourth page would get copied onto the page still being scanned.
    lookup = """    // MAD FPV Monitor: recognize every allocated framebuffer.
    bool do_copy = true;
    uint8_t draw_buf_fb_index = 0;
    for (uint8_t i = 0; i < dpi_panel->num_fbs; ++i) {
        if ((uintptr_t)draw_buffer - (uintptr_t)dpi_panel->fbs[i] < fb_size) {
            draw_buf_fb_index = i;
            do_copy = false;
            break;
        }
    }

"""
    return (source[:start] + lookup + source[end:]).encode()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("original", type=Path)
    parser.add_argument("destination", type=Path)
    args = parser.parse_args()
    if args.original.resolve() == args.destination.resolve():
        raise ValueError("Do not overwrite the ESP-IDF source.")
    result = four_pages(args.original.read_bytes())
    if not args.destination.exists() or args.destination.read_bytes() != result:
        args.destination.parent.mkdir(parents=True, exist_ok=True)
        args.destination.write_bytes(result)


if __name__ == "__main__":
    main()
