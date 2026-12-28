# SPDX-License-Identifier: GPL-2.0-only
# elrs-pocket: an ExpressLRS receiver and transmitter on the M5Stack Cardputer Zero's own Wi-Fi chip. Needs fftw3f, and nothing else.
#   cmake -B build && cmake --build build && ctest --test-dir build
# The tests run on any Linux; the app opens there too (elrs-pocket --fb none).
cmake_minimum_required(VERSION 3.21)
project(elrs_pocket CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(FFTW3F REQUIRED IMPORTED_TARGET fftw3f)
find_package(Threads REQUIRED)

# The decoder and the hop follower: fpvNOW's, unchanged (third_party/README.md)
add_library(elrs STATIC third_party/fpvnow/third_party/wsdr-studio/elrs.cpp third_party/fpvnow/src/elrs_follow.cpp)
target_include_directories(elrs PUBLIC third_party/fpvnow/src third_party/fpvnow/third_party/wsdr-studio)
target_link_libraries(elrs PUBLIC PkgConfig::FFTW3F)
# (-fno-math-errno: sqrtf as an instruction, not libm's, which is newer than the device's when this is cross-built)
target_compile_options(elrs PRIVATE -O3 -fcx-limited-range -fno-math-errno)

add_library(chip STATIC chip/cyw43_chip.cpp chip/cyw43.cpp chip/cyw43_tx.cpp)
target_include_directories(chip PUBLIC chip)
add_library(link STATIC src/radio/crsf.cpp src/radio/packet.cpp src/radio/ports.cpp)
target_include_directories(link PUBLIC src/radio)
target_link_libraries(link PUBLIC elrs)
add_executable(elrs-radio src/radio/main.cpp)
target_link_libraries(elrs-radio PRIVATE link chip Threads::Threads)

add_executable(elrs-pocket src/app/main.cpp src/app/app.cpp src/app/radio.cpp src/app/draw.cpp src/app/fb.cpp src/app/input.cpp src/app/lease.cpp)
foreach(t chip link elrs-radio elrs-pocket)
  target_compile_options(${t} PRIVATE -Wall -Wextra -fno-math-errno)
endforeach()

enable_testing()
add_executable(link_test tests/link_test.cpp src/app/app.cpp src/app/radio.cpp src/app/draw.cpp src/app/fb.cpp src/app/input.cpp)
target_link_libraries(link_test PRIVATE link Threads::Threads util)
target_compile_options(link_test PRIVATE -Wall -Wextra)
add_test(NAME link COMMAND link_test)
add_executable(follow_test third_party/fpvnow/tests/elrs_follow_test.cpp)
target_link_libraries(follow_test PRIVATE elrs)
add_test(NAME follow COMMAND follow_test)
