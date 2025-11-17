cmake_minimum_required(VERSION 3.31)
set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED True)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)

set(PICO_BOARD "pico")
set(PICO_COMPILER "pico_arm_cortex_m0plus_gcc")
if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
	set(PICO_DEOPTIMIZED_DEBUG 1)
endif()
set(PICO_NO_UF2 1)													#avoid generating UF2 output
set(PICO_PLATFORM "rp2040")
set(PICO_SDK_PATH "./pico-sdk")
set(PICO_USE_FASTEST_SUPPORTED_CLOCK 1)
include(./pico-sdk/external/pico_sdk_import.cmake)

project(midi_player_device C CXX ASM)
add_executable(midi_player_device main.c own_pwm.c own_usb.c interrupts.c)

set(PROJECT_TARGET_PICO ON)
set(USB_DPRAM_MAX "(0x180 + 64)")									#64 bytes for endpoint scratch buffer
set(USB_ENDPOINT_COUNT 3)											#required EP0 in/out and EP1 bulk in

add_subdirectory(./usb_base_pico usb_base_pico)
if (NOT TARGET utilities)
	add_subdirectory(./utilities utilities)
endif()
target_link_libraries(midi_player_device usb_base_pico utilities)

pico_sdk_init()
pico_enable_stdio_uart(midi_player_device 1)
pico_enable_stdio_usb(midi_player_device 0)
pico_add_extra_outputs(midi_player_device)
pico_generate_pio_header(midi_player_device ${CMAKE_CURRENT_LIST_DIR}/own_pwm.pio)
target_link_libraries(midi_player_device hardware_dma hardware_pio hardware_resets pico_stdlib)

#Jansson library
#**************************************************************************************
set(jansson_DIR "./Jansson/build/pico/lib/cmake/jansson")
find_package(jansson 4.14.0 REQUIRED)

target_link_libraries(midi_player_device jansson::jansson)
#**************************************************************************************

#compile options
#***************************************************************************************
target_compile_options(midi_player_device PUBLIC "-Wall" PUBLIC "-Wextra")

if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
	target_compile_options(midi_player_device PUBLIC "-g" PUBLIC "-DPARAM_ASSERTIONS_ENABLE_ALL")
elseif (${CMAKE_BUILD_TYPE} STREQUAL Release)
	target_compile_options(midi_player_device PUBLIC "-DNDEBUG" PUBLIC "-O3")
endif()
#***************************************************************************************

#to use TinyUSB header file, we also need to have 'tusb_config.h' in current directory
target_include_directories(midi_player_device PUBLIC "./tinyusb/src"
	PUBLIC ${CMAKE_CURRENT_LIST_DIR})
