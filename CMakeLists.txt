cmake_minimum_required(VERSION 3.16)
project(gba_emulator CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Debug)
endif()
# Warnings-as-errors in Debug (Step 01 acceptance).
add_compile_options(-Wall -Wextra -Werror $<$<CONFIG:Debug>:-Wno-unused-function>)

# --- gba_core: static lib, NO GUI/audio deps (architectural contract) ---
add_library(gba_core STATIC
  src/core/gba.cpp
  src/core/bus.cpp
  src/core/mmio.cpp
)
target_include_directories(gba_core PUBLIC include src)

# --- gba_cli: headless driver ---
add_executable(gba_cli src/cli/main.cpp)
target_link_libraries(gba_cli PRIVATE gba_core)
# vendored stb_image_write lives in tools/
target_include_directories(gba_cli PRIVATE tools)

# --- gba_gui: placeholder until Step 14 ---
add_executable(gba_gui src/gui/main.cpp)

# --- Step 03 unit tests: MMIO registry + loop-trace acceptance harness ---
add_executable(gba_tests tests/mmio_test.cpp)
target_link_libraries(gba_tests PRIVATE gba_core)
