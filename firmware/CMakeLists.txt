cmake_minimum_required(VERSION 3.20.0)

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(toothbrush_firmware)

target_sources(app PRIVATE src/main.c src/led_anim.c src/button_debounce.c src/app_fsm.c src/ble_service.c)
