cmake_minimum_required(VERSION 3.31)
set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED True)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)

option(PROJECT_TARGET_PICO "True if project target is for Pico." OFF)

if (${PROJECT_TARGET_PICO})
	set(PICO_BOARD "pico")
	set(PICO_COMPILER "pico_arm_cortex_m0plus_gcc")
	if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
		set(PICO_DEOPTIMIZED_DEBUG 1)
	endif()
	set(PICO_NO_UF2 1)												#avoid generating UF2 output
	set(PICO_PLATFORM "rp2040")
	set(PICO_SDK_PATH "./pico-sdk")
	set(PICO_USE_FASTEST_SUPPORTED_CLOCK 1)
	set(Pioasm_FOUND 1)												#avoid building PIOASM compiler
	include(./pico-sdk/external/pico_sdk_import.cmake)
endif()

project(utilities VERSION 1.0 LANGUAGES C CXX)
add_library(utilities logging.c logging.cpp main.c main.cpp simd.c)
target_include_directories(utilities PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

if (${PROJECT_TARGET_PICO})
	pico_sdk_init()
	pico_enable_stdio_uart(utilities 1)
	pico_enable_stdio_usb(utilities 0)
	
	target_link_libraries(utilities pico_rand pico_stdlib)
endif()

#fmt library
#***************************************************************************************
if (${PROJECT_TARGET_PICO})
	set(fmt_DIR "./libfmt/build/pico/lib/cmake/fmt")
endif()
find_package(fmt 12.1.0 REQUIRED)

target_compile_definitions(utilities PUBLIC FMT_BUILTIN_TYPES=0 FMT_OPTIMIZE_SIZE=3)
if (${PROJECT_TARGET_PICO})
	target_compile_definitions(utilities PUBLIC FMT_USE_EXCEPTIONS=0 FMT_USE_RTTI=0)
	target_link_libraries(utilities fmt::fmt-header-only)
else()
	target_link_libraries(utilities fmt::fmt)
	
	find_package(spdlog 1.16.0 REQUIRED)
	target_compile_options(utilities PUBLIC "-DSPDLOG_DISABLE_DEFAULT_LOGGER" "-DSPDLOG_FMT_EXTERNAL")
	target_link_libraries(utilities spdlog::spdlog)
endif()
#***************************************************************************************

#compile options
#***************************************************************************************
target_compile_options(utilities PUBLIC "-Wall" PUBLIC "-Wextra")
if (${PROJECT_TARGET_PICO})
	set_source_files_properties(logging.cpp PROPERTIES COMPILE_OPTIONS "-fno-rtti;-fno-exceptions")
endif()

if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
	target_compile_options(utilities PUBLIC "-g" PUBLIC "-DPARAM_ASSERTIONS_ENABLE_ALL")
elseif (${CMAKE_BUILD_TYPE} STREQUAL Release)
	target_compile_options(utilities PUBLIC "-DNDEBUG" PUBLIC "-O3")
endif()
#***************************************************************************************
