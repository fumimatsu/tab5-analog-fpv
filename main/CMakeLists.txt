idf_component_register(
    SRCS "app_main.c" "bench.c" "receiver.c" "protocol.c" "watch.c" "meter.c" "pattern.c"
         "stream.c" "video.c" "video_pie.S" "chroma.c" "ui.c" "display_ppa.c" "screen.c" "ui_ja.c"
    INCLUDE_DIRS "."
    REQUIRES m5stack_tab5 usb_host_cdc_acm esp_timer esp_driver_parlio esp_driver_gpio nvs_flash
             esp_driver_usb_serial_jtag esp_driver_pcnt esp_app_format esp_mm esp_driver_ppa esp_lcd
)

# P4 shares the cache-operation lock with the PARLIO RX_DONE ISR. IDF
# 5.4.2 can only chunk C2M, while SRM also invalidates large M2C ranges.
# Keep this adaptation private to the display drivers in this build.
foreach(component IN ITEMS esp_driver_ppa esp_lcd)
    idf_component_get_property(display_driver ${component} COMPONENT_LIB)
    target_compile_definitions(${display_driver} PRIVATE esp_cache_msync=tab5_display_msync)
endforeach()
