cmake_minimum_required(VERSION 3.16)
set(IDF_TARGET "esp32p4")
if(NOT PYTHON)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)
    set(PYTHON "${Python3_EXECUTABLE}")
endif()
execute_process(COMMAND "${PYTHON}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_bsp.py"
                COMMAND_ERROR_IS_FATAL ANY)
set(EXTRA_COMPONENT_DIRS "${CMAKE_CURRENT_SOURCE_DIR}/.deps/components")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(tab5_c5rx_test VERSION 0.9.1)

# Keep the SDK checkout untouched. Replace only the DPI translation unit
# of this target. Other ESP-IDF projects still use their stock driver.
idf_component_get_property(lcd_driver esp_lcd COMPONENT_LIB)
idf_component_get_property(lcd_dir esp_lcd COMPONENT_DIR)
set(dpi_source "${lcd_dir}/dsi/esp_lcd_panel_dpi.c")
set(dpi_local "${CMAKE_CURRENT_BINARY_DIR}/tab5_dpi/esp_lcd_panel_dpi.c")
set(dpi_tool "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_dpi.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
             "${dpi_source}" "${dpi_tool}" "${CMAKE_CURRENT_SOURCE_DIR}/tools/prepare_bsp.py")
execute_process(COMMAND "${PYTHON}" "${dpi_tool}" "${dpi_source}" "${dpi_local}"
                COMMAND_ERROR_IS_FATAL ANY)
get_target_property(lcd_sources ${lcd_driver} SOURCES)
set(dpi_matches ${lcd_sources})
list(FILTER dpi_matches INCLUDE REGEX "(^|/)dsi/esp_lcd_panel_dpi[.]c$")
list(LENGTH dpi_matches dpi_count)
if(NOT dpi_count EQUAL 1)
    message(FATAL_ERROR "Expected one DPI source from ESP-IDF v5.4.2")
endif()
list(REMOVE_ITEM lcd_sources ${dpi_matches})
set_property(TARGET ${lcd_driver} PROPERTY SOURCES ${lcd_sources} "${dpi_local}")
target_include_directories(${lcd_driver} PRIVATE "${lcd_dir}/dsi")
