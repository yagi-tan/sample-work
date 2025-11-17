cmake_minimum_required(VERSION 3.31)
set(CMAKE_BUILD_TYPE Debug)
set(CMAKE_C_STANDARD 23)
set(CMAKE_C_STANDARD_REQUIRED True)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED True)

project(midi_player_host LANGUAGES C CXX)
add_executable(midi_player_host main.cpp midi_extract.cpp usb_xfer.cpp)

#midifile library
cmake_policy(SET CMP0077 NEW)
set(BUILD_MIDILIBRARY_ONLY ON CACHE BOOL "")
add_subdirectory(./midifile midifile)
target_include_directories(midi_player_host SYSTEM PRIVATE ${midifile_SOURCE_DIR}/include)
target_link_libraries(midi_player_host PRIVATE midifile)

#libusb library
cmake_pkg_config(EXTRACT libusb-1.0 >=1.0.29 REQUIRED)
target_compile_options(midi_player_host PRIVATE ${CMAKE_PKG_CONFIG_INCLUDES})
target_link_directories(midi_player_host PRIVATE ${CMAKE_PKG_CONFIG_LIBDIRS})
target_link_libraries(midi_player_host PRIVATE ${CMAKE_PKG_CONFIG_LIBNAMES})

#nlohmann library
cmake_pkg_config(EXTRACT nlohmann_json >=3.12.0 REQUIRED)
target_compile_options(midi_player_host PRIVATE ${CMAKE_PKG_CONFIG_INCLUDES})

add_subdirectory(./utilities utilities)
target_link_libraries(midi_player_host PRIVATE utilities)

#compile options
#***************************************************************************************
target_compile_options(midi_player_host PRIVATE "-Wall" "-Wextra")

if (${CMAKE_BUILD_TYPE} STREQUAL Debug)
	target_compile_options(midi_player_host PRIVATE "-g")
elseif (${CMAKE_BUILD_TYPE} STREQUAL Release)
	target_compile_options(midi_player_host PRIVATE "-DNDEBUG" "-O3" "-flto")
endif()
#***************************************************************************************
