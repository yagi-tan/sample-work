cmake_minimum_required(VERSION 4.2.0)
set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(PICO_BOARD "pico")
set(PICO_COMPILER "pico_arm_cortex_m0plus_gcc")
if(${CMAKE_BUILD_TYPE} STREQUAL Debug)
	set(PICO_DEOPTIMIZED_DEBUG ON)
endif()
set(PICO_NO_UF2 ON)													#avoid generating UF2 output
set(PICO_PLATFORM "rp2040")
set(PICO_SDK_PATH "./pico-sdk")
set(PICO_USE_FASTEST_SUPPORTED_CLOCK ON)
include(./pico-sdk/external/pico_sdk_import.cmake)

project(ds1302_freertos LANGUAGES C CXX ASM)
add_executable(${PROJECT_NAME} ds1302.c interrupts.c main.c)

#FreeRTOS kernel-related setup
#***************************************************************************************
add_subdirectory("./FreeRTOS/portable/ThirdParty/GCC/RP2040" FreeRTOS-Kernel)

#for 'FreeRTOSConfig.h', assumed to be in same folder with this 'CMakeLists.txt'
target_include_directories(${PROJECT_NAME} PRIVATE ${CMAKE_CURRENT_LIST_DIR})
target_link_libraries(${PROJECT_NAME} PRIVATE FreeRTOS-Kernel-Heap4 FreeRTOS-Kernel-Static)
#***************************************************************************************

#base64 library
#**************************************************************************************
set(base64_DIR "./Base64/build/pico/lib/cmake/base64")
find_package(base64 0.5.2 REQUIRED)

target_link_libraries(${PROJECT_NAME} PRIVATE aklomp::base64)
#**************************************************************************************

#utility library
#***************************************************************************************
set(PROJECT_TARGET_PICO ON)
add_subdirectory(./utilities utilities)

target_link_libraries(${PROJECT_NAME} PRIVATE utilities)
#***************************************************************************************

pico_sdk_init()
pico_enable_stdio_uart(${PROJECT_NAME} ON)
pico_enable_stdio_usb(${PROJECT_NAME} OFF)
pico_add_extra_outputs(${PROJECT_NAME})
pico_generate_pio_header(${PROJECT_NAME} ${CMAKE_CURRENT_LIST_DIR}/ds1302.pio)
target_link_libraries(${PROJECT_NAME} PRIVATE hardware_dma hardware_pio hardware_rtc pico_stdlib)

#compile options
#***************************************************************************************
target_compile_options(${PROJECT_NAME} PRIVATE "-Wall" "-Wextra")

if(${CMAKE_BUILD_TYPE} STREQUAL Debug)
	target_compile_options(${PROJECT_NAME} PRIVATE "-g" "-DPARAM_ASSERTIONS_ENABLE_ALL")
elseif(${CMAKE_BUILD_TYPE} STREQUAL Release)
	target_compile_options(${PROJECT_NAME} PRIVATE "-DNDEBUG" "-O3")
endif()
#***************************************************************************************
