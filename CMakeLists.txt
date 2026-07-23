cmake_minimum_required(VERSION 3.16.0)
# 本网关不使用任何 LCD。esp_lcd 仅作为默认组件被拖入编译，而其
# esp_lcd_panel_rgb.c 的 rgb_panel_draw_bitmap 在 espressif32@6.13.0
# 自带的 xtensa-gcc（-Og）下有确定性 ira 段错误（GCC ICE）。直接排除，
# 既绕开 ICE 又省构建时间/空间，不影响任何已用功能。
set(EXCLUDE_COMPONENTS esp_lcd)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(GD6)
