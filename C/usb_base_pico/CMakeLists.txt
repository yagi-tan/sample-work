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
set(Pioasm_FOUND 1)													#avoid building PIOASM compiler
include(./pico-sdk/external/pico_sdk_import.cmake)

project(usb_base_pico VERSION 1.0 LANGUAGES C CXX ASM)
add_library(usb_base_pico device.c device_low.c)
target_include_directories(usb_base_pico PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

pico_sdk_init()
pico_enable_stdio_uart(usb_base_pico 1)
pico_enable_stdio_usb(usb_base_pico 0)
target_link_libraries(usb_base_pico hardware_dma hardware_irq hardware_resets pico_stdlib)

set(PROJECT_TARGET_PICO ON)
if (NOT TARGET utilities)
	add_subdirectory(./utilities utilities)
endif()
target_link_libraries(usb_base_pico utilities)

#compile options
#***************************************************************************************
if (NOT DEFINED USB_DPRAM_MAX)
	message("USB_DPRAM_MAX not defined; defaults to 0x180.")
	set(USB_DPRAM_MAX "(0x180)")									#effectively 0 for endpoint scratch
endif()
if (NOT DEFINED USB_ENDPOINT_COUNT)
	message("USB_ENDPOINT_COUNT not defined; defaults to 2.")
	set(USB_ENDPOINT_COUNT 2)										#required EP0 in/out
endif()
target_compile_definitions(usb_base_pico PUBLIC USB_DPRAM_MAX=${USB_DPRAM_MAX}
	USB_ENDPOINT_COUNT=${USB_ENDPOINT_COUNT})
target_compile_options(usb_base_pico PUBLIC "-Wall" PUBLIC "-Wextra")

if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
	target_compile_options(usb_base_pico PUBLIC "-g" PUBLIC "-DPARAM_ASSERTIONS_ENABLE_ALL")
elseif (${CMAKE_BUILD_TYPE} STREQUAL Release)
	target_compile_options(usb_base_pico PUBLIC "-DNDEBUG" PUBLIC "-O3")
endif()
#***************************************************************************************

#to use TinyUSB header file, we also need to have 'tusb_config.h' in current directory
target_include_directories(usb_base_pico PUBLIC "./tinyusb/src")
